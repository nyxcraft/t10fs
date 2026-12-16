/*
 * cmd_mkfs.c -- `t10fs mkfs`, creating a TOPS-10 file structure.
 *
 *   t10fs mkfs [-p packing] [-B words] [-b blocks] [-c blocks-per-cluster]
 *              [-s NAME] [-U NAME] [-f] image
 *
 * TOPS-10 calls this REFRESH and does it from the ONCE-only dialogue; the
 * module that does the work is REFSTR.MAC, which is where the layout below
 * comes from.
 *
 * IT DOES NOT GO THROUGH write.c, and that is not a hole in the one-mutation-
 * path rule.  That rule is about changing a structure, and there is no
 * structure here to change: this makes the HOM block that a structure IS.
 * Everything it writes, it writes once, in order, into an image -- and the
 * moment it has finished, every other tool takes over.  The test for it is
 * therefore not "does it look right" but `t10fs check`, and then putting files
 * into what it made.
 *
 * THE GEOMETRY, and which parts are choices:
 *
 *   blocks per cluster    a CHOICE.  The ONCE dialogue asks the operator, and
 *                         it trades space wasted per file against the size of
 *                         the SAT.  Every sample pack here uses 10.
 *   blocks per supercluster  set equal to the cluster.  All five real packs
 *                         have them equal, and it is the arrangement that makes
 *                         every cluster boundary a legal place for a RIB --
 *                         which matters because a directory entry names a RIB
 *                         by a compressed file pointer, and a CUP is a
 *                         super-cluster index.
 *   SAT blocks per unit   COMPUTED, and the monitor's own arithmetic.  ONCMOD's
 *                         GETSPU offers as its default and minimum
 *
 *                             nclusters / (MXSADA * 36) + 1,   MXSADA == 118
 *
 *                         and 30780 clusters over 118*36 gives 7, plus 1 is 8 --
 *                         which is what every sample pack carries.
 *
 * THE SKELETON.  It makes what REFRESH makes: HOME.SYS, SAT.SYS, BADBLK.SYS and
 * SWAP.SYS, the MFD, and [1,4] with all four entered in it.  For a long time it
 * made only the HOM block, a SAT and an MFD, which works -- such a structure
 * mounts, boots and holds files -- and is not FINISHED: its own SAT.SYS had a
 * RIB that no directory pointed at, HOMHMS, HOMBAD and HOMSWP named nothing, and
 * thousands of clusters were marked in use with no file claiming them.  Now
 * every cluster the SAT calls used belongs to a file, which is a property a
 * checker can state.
 *
 * What it still does NOT do: cylinders, tracks, sectors, unit types, real bad
 * regions, or SNAP.SYS and RECOV.SYS.  The geometry would be inventing facts
 * about a drive that does not exist.  The two files are a different matter and
 * not an omission at all: REFSTR allocates each only when the operator supplied
 * a block count and skips it otherwise --
 *
 *      NOCRS:  SKIPN   T4,SNPBKN       ;SKIP OF ALLOCATE CRASH.EXE
 *              JRST    NOSNP           ;NO SNAP.SYS
 *
 * -- so zero is the count that means skip, and a structure REFRESHed without
 * them is an ordinary one.  CRASH.EXE is made when `-C K` gives its size, for
 * the same reason: ONCMOD asks, and there is no honest default.
 */

#define _POSIX_C_SOURCE 200809L

#include "cmds.h"
#include "util.h"
#include "image.h"
#include "t10fs.h"
#include "t10pack.h"
#include "t10text.h"
#include "structure.h"
#include "write.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>

/* ONCMOD GETSPU: `IDIVI T2,<MXSADA==^D118>*^D36`. */
#define MK_MXSADA 118

/*
 * THE HOME AREA -- the blocks at the front of a unit that belong to HOME.SYS
 * rather than to any user file.  COMMOD.MAC gives every one of them:
 *
 *      LBNHOM  1   the primary HOM block          LB2HOM 10  the redundant one
 *      LBOBAT  1   BAT block, at HOM+1            -- so blocks 2 and 11
 *      LBOISW  2   ISW block, at HOM+2 ("NOTE THAT ISW BLOCK IS OBSOLETE")
 *      FBOOTB  4   first block of the boots       NBOOTB 4   how many
 *
 * so the highest is LB2HOM+LBOISW = 12, and HOME.SYS covers every cluster up to
 * and including the one holding it.  On a ten-block cluster that is clusters 0
 * and 1, blocks 0-19, which is exactly the `cnt=2` pointer the reference pack's
 * HOME.SYS carries.  Block 0 is in it too: REFSTR's GETHMC allocates it first,
 * and it is the reason HOME.SYS[1,4] is the one file FILIO lets do I/O to
 * block 0 without a stopcode.
 */
#define MK_LB2HOM 10
#define MK_LBOISW 2
#define MK_HOMETOP (MK_LB2HOM + MK_LBOISW)

/* COMMOD: `ND MFDSIZ,^D30 ;NO. OF BLOCKS FOR INITIAL MFD SET BY REFRESHER`,
 * with ONCMOD's "MAKE UFD'S FOR [1,1] AND [1,4] EXTRA LONG TO MINIMISE DSK
 * READ" -- so both directories get it. */
#define MK_MFDSIZ 30
/*
 * THE SMALLEST DIRECTORY THAT IS A DIRECTORY.  A file's allocation includes
 * both its RIBs, so three blocks is the floor: the primary RIB, one block for
 * entries, and the redundant copy.  A directory given less than that is
 * created, checks clean, and can never receive a file -- `put` correctly
 * reports that it owns zero data blocks, which reads like a bug in `put`.
 *
 * This is the same floor `partition` in write.c enforces when it splits a file
 * across RIBs, and for the same reason.  It only bites at very small cluster
 * sizes: at the ten blocks per cluster an RP06 gets, one cluster is already
 * more than three blocks, which is why `-c 1` was the only setting that broke.
 */
#define MK_DIRMIN 3

/*
 * THE UFDs REFRESH CREATES, in the order REFSTR creates them, with the access
 * code each one gets.  Every PPN here is a COMMOD symbol and every protection is
 * a REFSTR line, and the reference pack's MFD carries exactly these seven, in
 * exactly this order, ahead of the ones CREDIR added to it later.
 *
 * [1,1] and [1,4] get MFDSIZ blocks -- "MAKE UFD'S FOR [1,1] AND [1,4] EXTRA
 * LONG TO MINIMISE DSK READ" -- and the rest get one cluster, which is what the
 * reference pack's [3,3], [10,1], [1,2], [1,5] and [1,3] all have.  One cluster
 * unless a cluster is smaller than MK_DIRMIN blocks, in which case they get
 * that many: below three blocks a directory cannot hold a RIB, an entry block
 * and the copy, and is created unusable.
 *
 * THE NUMBERS ARE OCTAL, and written that way so a reader can check them against
 * `XPNPPN::XWD 10,1` by eye.  A PPN is octal wherever TOPS-10 writes one, and
 * decimal 10 here made [12,1] -- a directory that looks plausible, is not the one
 * the monitor dumps crashes into, and would have been found by nothing.
 */
static const struct mkufd {
	unsigned proj, prog;
	uint64_t prot;
	const char *why;
} mk_ufd[] = {
	{01, 01, T10_MFDPRV, "MFDPPN -- the MFD, and it lists itself"},
	{01, 04, T10_SYSPRV, "SYSPPN -- SYS:"},
	{03, 03, 0777, "SPLPPN -- GALAXY spooling; REFSTR: infinitely writeable"},
	{010, 01, 0750, "XPNPPN -- crashes are dumped here; REFSTR: dont want people reading"},
	{01, 02, T10_PRVUFD, "FFAPPN -- full file access, the operator"},
	{01, 05, T10_SYSPRV, "NEWPPN -- the experimental SYS"},
	{01, 03, T10_SYSPRV, "OLDPPN -- the old SYS; REFSTR leaves CURPRT as it was"},
};

#define MK_NUFD (sizeof mk_ufd / sizeof mk_ufd[0])

struct mk {
	t10_image im;
	unsigned wpb;
	uint64_t nblocks, bpc, bsc, scu, spu, nclu, cps, wps;
	/* A hand-aligned column; see .clang-format. */
	/* clang-format off */
	uint64_t sat, mfd;    /* the blocks their RIBs go at */
	uint64_t home, bad, swp, sysufd; /* ...and the rest of the skeleton */
	uint64_t crash, k4c, crashblk;	 /* CRASH.EXE: RIB block, K words, data blocks */
	uint64_t ufdblk[MK_NUFD];	 /* where each skeleton UFD's RIB goes */
	uint64_t ufdclu[MK_NUFD];	 /* ...and how many clusters it gets */
	uint64_t sat2, home2, bad2, swp2; /* their redundant RIBs */
	uint64_t dirclu;      /* clusters a directory gets: MFDSIZ rounded up */
	uint64_t minclu;      /* ...and the floor for the rest: MK_DIRMIN blocks */
	uint64_t homeclu;     /* clusters HOME.SYS covers at the front of the unit */
	uint64_t swap, nswap; /* the swapping area, in blocks */
	uint64_t satblk;      /* the first SAT block */
	/* clang-format on */
	char strname[7], unitname[7];
	uint64_t *w;
	uint8_t *used; /* one byte per cluster, while it is being built */
};

static int
wr(struct mk *m, uint64_t blk)
{
	char err[T10_ERRSZ];

	if (t10_image_write_block(&m->im, blk, m->w, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs mkfs: %s\n", err);
		return -1;
	}
	return 0;
}

static void
zero(struct mk *m)
{
	memset(m->w, 0, (size_t)m->wpb * sizeof *m->w);
}

/*
 * A RIB, in the same shape write.c builds one -- deliberately, because these
 * are the first files on the structure and the ones every later tool measures
 * itself against.  `ptr` is a run of clusters; the system files here are all
 * contiguous, so one pointer each is enough.
 */
static void
rib(struct mk *m, uint64_t ppn, uint64_t nam, uint64_t ext, uint64_t siz, uint64_t alc,
    uint64_t sts, uint64_t prot, uint64_t qta, uint64_t ufdblk, uint64_t self,
    const uint64_t *cl, const uint64_t *cnt, unsigned nptr)
{
	unsigned i, k;

	zero(m);
	m->w[T10_RIB_FIR] = ((uint64_t)((-(int64_t)T10_RIB_NPTR) & 0777777) << 18) |
			    (uint64_t)(T10_RIB_ACT + 1);
	m->w[T10_RIB_PPN] = ppn;
	m->w[T10_RIB_NAM] = nam;
	m->w[T10_RIB_EXT] = ext;
	m->w[T10_RIB_SIZ] = siz;
	m->w[T10_RIB_ALC] = alc;
	m->w[T10_RIB_STS] = sts;
	/* RIBPRV bits 0-8.  These blocks carried zero, and zero in a directory
	 * is nine capability bits all off -- no lookups, no creates, no reads,
	 * for anybody.  The date half stays zero: nothing here knows when the
	 * structure was refreshed except the host clock, and REFSTR does not
	 * date the skeleton either. */
	m->w[T10_RIB_PRV] = prot << 27;
	m->w[T10_RIB_QTF] = m->w[T10_RIB_QTO] = qta;
	/*
	 * RIBUFD -- the RIB block of the directory this file appears in.  Left
	 * zero here for a long time, and every file mkfs made carried a zero
	 * where write.c's files carried the right value.
	 *
	 * Nothing this project owns noticed.  Both readers find a file through
	 * its directory ENTRY, so neither needs it; `check` had no opinion.  What
	 * noticed was TOPS-10, the first time anything asked for a WILDCARD:
	 *
	 *   .R DIRECT
	 *   *SYS:*.EXE
	 *   RIB error on DSKB0:[1,4].UFD[1,1]
	 *   %WLDLKP RIB or directory read error directory DSKB:[1,4]
	 *
	 * -- a plain lookup of any one of those files worked, and still does.
	 */
	m->w[T10_RIB_UFD] = ufdblk;
	t10_sixbit_pack_folded(m->unitname, &m->w[T10_RIB_DEV]);
	m->w[T10_RIB_ACT] = ((uint64_t)((-(int64_t)T10_ACTSTL) & 0777777) << 18) |
			    (uint64_t)T10_RIB_ACS;
	k = T10_RIB_ACT + 1;
	m->w[k++] = T10_RIP_NUB; /* unit-change pointer: unit 0 */
	for (i = 0; i < nptr; i++) {
		uint64_t p = 0;

		/* count / checksum / address, at the positions the HOM block's
		 * byte pointers give -- which this wrote, a moment ago. */
		p |= (cnt[i] & 07777) << 24;
		p |= (cl[i] & 077777);
		m->w[k++] = p;
	}
	m->w[T10_BLK_COD] = T10_CODRIB;
	m->w[T10_BLK_SLF] = self;
}

/*
 * A volume-label field: twelve characters as four 7-bit bytes per word, at the
 * positions ONCMOD's VOLPTT gives.  Blank-padded, because CHKVSY compares the
 * whole twelve and a real pack pads with spaces.
 */
static void
vol(uint64_t *w, const char *s)
{
	/* POINT 7,0,17 / POINT 7,0,9 / POINT 7,0,35 / POINT 7,0,27 */
	static const unsigned sh[4] = {18, 26, 0, 8};
	unsigned i;

	for (i = 0; i < T10_HOM_VOLW * 4; i++) {
		unsigned char c = (unsigned char)(*s ? *s++ : ' ');

		w[i / 4] |= ((uint64_t)(c & 0177)) << sh[i % 4];
	}
}

static void
use(struct mk *m, uint64_t clu)
{
	if (clu < m->nclu)
		m->used[clu] = 1;
}

int
cmd_mkfs(int argc, char **argv)
{
	const t10_pack *pk = t10_pack_for(T10_PACK_LE64);
	struct mk m;
	uint64_t want = 0, bpc = 10, cl[64], cnt[64], i, c;
	unsigned wpb = 0, nptr;
	char err[T10_ERRSZ];
	int c2, force = 0, system = 0, rc = 1;

	memset(&m, 0, sizeof m);
	snprintf(m.strname, sizeof m.strname, "DSKA");
	snprintf(m.unitname, sizeof m.unitname, "DSKA0");
	optind = 1;
	while ((c2 = getopt(argc, argv, "p:B:b:c:s:U:C:fS")) != -1) {
		switch (c2) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'B':
			if ((wpb = opt_wpb(optarg)) == 0)
				return 2;
			break;
		case 'b':
			if (parse_count(optarg, &want) < 0 || want == 0) {
				fprintf(stderr, "t10fs mkfs: '%s' is not a block count\n", optarg);
				return 2;
			}
			break;
		case 'c':
			if (parse_count(optarg, &bpc) < 0 || bpc == 0 || bpc > 4096) {
				fprintf(stderr, "t10fs mkfs: '%s' is not a cluster size\n", optarg);
				return 2;
			}
			break;
		case 's':
			snprintf(m.strname, sizeof m.strname, "%s", optarg);
			break;
		case 'U':
			snprintf(m.unitname, sizeof m.unitname, "%s", optarg);
			break;
		case 'f':
			force = 1;
			break;
		case 'S':
			system = 1;
			break;
		case 'C':
			/* K words for CRASH.EXE.  There is no default and there
			 * cannot be one: ONCMOD asks the operator (GETK4C), and
			 * on an RP its MONGEN entry is -1, meaning "ask".  A
			 * number invented here would be a fact about a machine
			 * that does not exist. */
			if (parse_count(optarg, &m.k4c) < 0 || m.k4c > 07777) {
				fprintf(stderr, "t10fs mkfs: -C wants K words for "
						"CRASH.EXE, 0 for none\n");
				return 2;
			}
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 1) {
	usage:
		fprintf(stderr,
			"usage: t10fs mkfs [-p packing] [-B words] [-b blocks] [-c blocks]\n"
			"                  [-s NAME] [-U NAME] [-C K] [-f] [-S] image\n"
			"  Creates a TOPS-10 file structure.  TOPS-10 calls this REFRESH.\n"
			"  -b  blocks in the unit (default: as many as the image holds)\n"
			"  -c  blocks per cluster (default 10, which every sample pack uses)\n"
			"  -s  structure name, -U unit name\n"
			"  -f  overwrite an image that already holds a structure\n"
			"  -S  this is the SYSTEM disk: put it first in the search list.\n"
			"      Without it a structure says it is not in the list at all,\n"
			"      which is right for a data pack and wrong for a bootable one.\n"
			"  -C  K words for CRASH.EXE, 0 for none, which is the default.\n"
			"      There cannot be a default: ONCMOD asks the operator for this\n"
			"      and its MONGEN entry for an RP is -1, meaning ask.  512 is\n"
			"      what the reference pack was refreshed with.\n"
			"  DESTRUCTIVE.  It writes the HOM and BAT blocks, HOME.SYS, SAT.SYS,\n"
			"  BADBLK.SYS, SWAP.SYS, a swapping area and the seven skeleton UFDs\n"
			"  REFRESH creates.  It does not invent real bad-block tables, and it\n"
			"  makes no SNAP.SYS or RECOV.SYS -- which is not an omission: REFSTR\n"
			"  skips both when the operator gives no block count, and zero is the\n"
			"  count that means skip.  See docs/on-disk-format.md.\n");
		return 2;
	}

	/* Create or open.  An image that already has a HOM block is refused
	 * without -f: `mkfs` on the wrong argument should cost a typo, not a
	 * structure. */
	if (want) {
		FILE *fp = fopen(argv[optind], "rb");
		int exists = fp != NULL;

		if (fp)
			fclose(fp);
		if (exists && !force) {
			fprintf(stderr, "t10fs mkfs: %s exists (use -f to overwrite)\n",
				argv[optind]);
			return 1;
		}
		if ((fp = fopen(argv[optind], "wb")) == NULL) {
			fprintf(stderr, "t10fs mkfs: %s: %s\n", argv[optind], strerror(errno));
			return 1;
		}
		/*
		 * Give the file its full size before writing anything into it.
		 * image.c refuses a block past the end -- correctly, that is the
		 * bound everything else relies on -- so an empty file has no
		 * block 1 to put a HOM block in.  Seeking past the end and
		 * writing one byte leaves a sparse file of exactly the right
		 * length.
		 */
		{
			unsigned bw = wpb ? wpb : T10_WORDS_PER_BLOCK;
			long sz = (long)(t10_pack_bytes(pk, bw) * want);

			if (fseek(fp, sz - 1, SEEK_SET) != 0 || fputc(0, fp) == EOF) {
				fprintf(stderr, "t10fs mkfs: %s: cannot make it %ld bytes: %s\n",
					argv[optind], sz, strerror(errno));
				fclose(fp);
				return 1;
			}
		}
		fclose(fp);
		if (t10_image_open(&m.im, argv[optind], pk, wpb, 1, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkfs: %s\n", err);
			return 1;
		}
		m.nblocks = want;
	}
	else {
		if (t10_image_open(&m.im, argv[optind], pk, wpb, 1, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkfs: %s\n", err);
			return 1;
		}
		m.nblocks = m.im.nblocks;
		if (m.nblocks == 0) {
			fprintf(stderr, "t10fs mkfs: %s holds no whole blocks; give -b\n",
				argv[optind]);
			goto out;
		}
	}
	m.wpb = m.im.wpb;

	/*
	 * The geometry.  A super cluster is a cluster: every real pack has them
	 * equal, and it makes every cluster boundary a legal place for a RIB.
	 */
	m.bpc = bpc;
	m.bsc = bpc;
	m.scu = m.nblocks / m.bsc;
	if (m.scu == 0) {
		fprintf(stderr, "t10fs mkfs: %llu blocks is less than one cluster of %llu\n",
			(unsigned long long)m.nblocks, (unsigned long long)m.bpc);
		goto out;
	}
	m.nblocks = m.scu * m.bsc; /* HOMBSC*HOMSCU is what the unit IS */
	m.nclu = m.nblocks / m.bpc;
	m.spu = m.nclu / (MK_MXSADA * 36) + 1; /* ONCMOD GETSPU */
	{
		uint64_t t = (m.nclu ? m.nclu - 1 : 0) / m.spu;

		m.cps = t + 1;
		m.wps = t / 36 + 1;
	}
	if (m.wps > m.wpb) {
		fprintf(stderr, "t10fs mkfs: that geometry needs %llu words of SAT bits per "
				"block and a block holds %u\n",
			(unsigned long long)m.wps, m.wpb);
		goto out;
	}
	m.homeclu = MK_HOMETOP / m.bpc + 1;
	m.dirclu = (MK_MFDSIZ + 2 + m.bpc - 1) / m.bpc;
	m.minclu = (MK_DIRMIN + m.bpc - 1) / m.bpc;
	/* The skeleton: the home area, a primary and a redundant RIB for each of
	 * HOME.SYS, SAT.SYS, BADBLK.SYS and SWAP.SYS, one cluster per SAT block,
	 * and two directories. */
	{
		uint64_t need = m.homeclu + 8 + m.spu + 2 * m.dirclu +
				(MK_NUFD - 2) * m.minclu;

		if (m.nclu < need + 1) {
			fprintf(stderr,
				"t10fs mkfs: %llu clusters is not enough for a structure; the "
				"HOM area, HOME.SYS, SAT.SYS, BADBLK.SYS, SWAP.SYS, the MFD "
				"and [1,4] need %llu\n",
				(unsigned long long)m.nclu, (unsigned long long)need);
			goto out;
		}
	}
	if (m.spu + 2 > 60) {
		fprintf(stderr, "t10fs mkfs: %llu SAT blocks needs more retrieval pointers than "
				"this writes\n",
			(unsigned long long)m.spu);
		goto out;
	}

	if ((m.w = calloc(m.wpb, sizeof *m.w)) == NULL ||
	    (m.used = calloc((size_t)m.nclu, 1)) == NULL) {
		fprintf(stderr, "t10fs mkfs: out of memory\n");
		goto out;
	}

	/*
	 * The layout.  Cluster 0 holds the primary HOM block at block 1, so a
	 * structure always starts the same way; the redundant copy goes at block
	 * 10 as it does on every sample pack.  Then SAT.SYS, then the MFD.
	 */
	for (i = 0; i < m.homeclu; i++)
		use(&m, i); /* HOME.SYS owns the whole home area */
	c = m.homeclu;
	m.home = c * m.bpc;
	use(&m, c++);
	m.home2 = c * m.bpc;
	use(&m, c++);
	m.sat = c * m.bpc;
	use(&m, c++);
	m.satblk = c * m.bpc;
	for (i = 0; i < m.spu; i++)
		use(&m, c + i);
	c += m.spu;
	m.sat2 = c * m.bpc;
	use(&m, c++);
	m.bad = c * m.bpc;
	use(&m, c++);
	m.bad2 = c * m.bpc;
	use(&m, c++);
	m.swp = c * m.bpc;
	use(&m, c++);
	m.swp2 = c * m.bpc;
	use(&m, c++);
	for (i = 0; i < MK_NUFD; i++) {
		uint64_t n = i < 2 ? m.dirclu : m.minclu, k;

		m.ufdblk[i] = c * m.bpc;
		m.ufdclu[i] = n;
		for (k = 0; k < n; k++)
			use(&m, c + k);
		c += n;
	}
	m.mfd = m.ufdblk[0];
	m.sysufd = m.ufdblk[1];
	/*
	 * CRASH.EXE, if asked for.  REFSTR creates it with FILDO, as an ordinary
	 * file of a given number of blocks rather than as one of the sparse
	 * skeleton files -- so its redundant RIB goes immediately after its last
	 * data block, and its RIBSIZ is the size asked for and not CMPSIZ's
	 * arithmetic.  ONCMOD turns K into blocks with `LSH T1,BLKSPK` and then
	 * `ADDI T1,4 ;ALLOCATE 1 MORE PAGE FOR EXE DIRECTORY`, so 512K is 4100
	 * blocks -- which is exactly what the reference pack's CRASH.EXE has.
	 */
	if (m.k4c > 0) {
		uint64_t db = m.k4c * (1024 / m.wpb) + 4;
		uint64_t n = (db + 2 + m.bpc - 1) / m.bpc, k;

		if (c + n < m.nclu) {
			m.crash = c * m.bpc;
			m.crashblk = db;
			for (k = 0; k < n; k++)
				use(&m, c + k);
			c += n;
		}
		else {
			fprintf(stderr, "t10fs mkfs: %lluK for CRASH.EXE needs %llu clusters "
					"and there are not that many left\n",
				(unsigned long long)m.k4c, (unsigned long long)n);
			goto out;
		}
	}
	/*
	 * A SWAPPING AREA.  Without one the monitor loads, runs its whole
	 * startup, and then stops with
	 *
	 *   % Insufficient swapping space allocated
	 *     Swapping space = 0K, memory size = 512K
	 *
	 * -- it rebuilds the swapping list "from the HOM blocks", so what it
	 * wants is HOMK4S, the K words of this unit given over to swapping, and
	 * HOMSLB, the first block of them.  A K word is 1024 words, and a block
	 * is 128, so eight blocks to the K.
	 *
	 * An eighth of the unit, which on an RP06 is about 4800K -- the same
	 * order as the 4807K a real pack carries.
	 *
	 * WHERE IT GOES IS NOT ARBITRARY.  A SAT block maps `cps` clusters, so
	 * the unit falls into `spu` regions of `cps*bpc` blocks, and on the
	 * reference pack every SAT block sits INSIDE the region it maps, at its
	 * first cluster: blocks 38480, 76960, 115440, ... for cps*bpc = 38480.
	 * Putting a swapping area of about one region's worth immediately after
	 * the front matter buries the start of region 1 underneath it -- and
	 * block 38480 is exactly where the monitor then put AVAIL.SYS, on top of
	 * space the SAT said was in use.
	 *
	 * A region is nclu/spu clusters and the swapping area is nclu/8, so when
	 * spu is 8 they are the same size and there is exactly one place a
	 * contiguous area of that size fits without covering a region start: one
	 * cluster past one.  The reference pack does the same thing -- its
	 * swapping area runs from block 134672 to 173127 and its SAT 4, which
	 * "should" be at 153920, was moved to 173130, just past the end.
	 */
	m.swap = c * m.bpc;
	m.nswap = (m.nblocks / 8) / m.bpc * m.bpc;
	if (m.nswap > 0 && m.spu > 1) {
		/* Mid-unit, one cluster past a region start, so that every
		 * region start stays free for the SAT block that belongs there. */
		uint64_t k = m.spu / 2;

		if (k * m.cps + 1 + m.nswap / m.bpc <= m.nclu)
			m.swap = (k * m.cps + 1) * m.bpc;
	}
	if (m.nswap > 0) {
		uint64_t s, sc = m.swap / m.bpc;

		for (s = 0; s < m.nswap / m.bpc; s++)
			use(&m, sc + s);
	}

	/* ---- the HOM block, and the copy it names ---- */
	zero(&m);
	t10_sixbit_pack_folded("HOM", &m.w[T10_HOM_NAM]);
	t10_sixbit_pack_folded(m.unitname, &m.w[T10_HOM_HID]);
	t10_sixbit_pack_folded(m.strname, &m.w[T10_HOM_SNM]);
	m.w[T10_HOM_LUN] = 0;
	/*
	 * THE UNIT'S NAME WITHIN THE STRUCTURE, and the ring it sits in.
	 *
	 * HOMLOG is not decoration: MOVUNI copies it straight into UNILOG, and
	 * the monitor tests UNILOG for zero to mean "UNIT IS NOT IN A FILE
	 * STRUCTURE" (FILUUO's DSKR2).  A structure written with zero there is
	 * one whose only unit does not admit to belonging to it.
	 *
	 * HOMNXT stays zero -- "0 IF THIS UNIT IS LAST OR ONLY UNIT" -- but
	 * HOMPRV does NOT, and the asymmetry is real.  ONCMOD's HOMWR1 walks the
	 * unit ring looking for the unit whose successor is this one, and on a
	 * one-unit structure that search comes back to the unit itself.  The
	 * reference pack has its own ID there with HOMNXT zero, which is what
	 * that loop produces, so it is not an inconsistency to tidy up.
	 */
	t10_sixbit_pack_folded(m.unitname, &m.w[T10_HOM_LOG]);
	t10_sixbit_pack_folded(m.unitname, &m.w[T10_HOM_PRV]);
	/*
	 * HOMGRP, "NO. OF BLOCKS (NOT CLUSTERS) PER GROUP TO TRY FOR ON
	 * SEQUENTIAL OUTPUT ALLOCATION" -- and the monitor USES it: MOVUNI puts
	 * it in UNIGRP's left half, and FILUUO's CREAL4 takes it as the number
	 * of blocks to allocate for a four-word ENTER.  Zero there is an ENTER
	 * that allocates nothing.
	 *
	 * 30 is the value ONCMOD's own table gives, in GRPDEF, for every
	 * controller a pack like this could be on -- `X (RP , 30, 10, ...)`,
	 * where the 10 beside it is the blocks per cluster we also use.  Only
	 * the fixed-head and floppy entries differ, at 10.
	 */
	m.w[T10_HOM_GRP] = 30;
	/*
	 * NOT in the system search list.  COMMOD gives HOMSRC as the structure's
	 * position in it, "0...N", with -1 meaning it is not in the list -- and
	 * zero is a POSITION, not an absence.  A structure created here that
	 * left it zero was claiming first place beside the system disk, and the
	 * monitor said so:
	 *
	 *   % System search list errors:
	 *           Structure       Position
	 *             DSKN              0
	 *             DSKB              0
	 */
	m.w[T10_HOM_SRC] = system ? 0 : T10_WORD_MASK; /* 0 = first, -1 = not in it */
	m.w[T10_HOM_HOM] = (UINT64_C(1) << 18) | 012;
	m.w[T10_HOM_BSC] = m.bsc;
	m.w[T10_HOM_SCU] = m.scu;
	/*
	 * The retrieval pointer field widths, as byte pointers, exactly as every
	 * sample pack carries them: 12 bits of count, 9 of checksum, 15 of
	 * address, tiling the word.
	 *
	 * Only the LEFT HALF of these is ever read back.  ONCMOD's MOVSTR does
	 * `HLLZ T1,HOMCNP(P1) / TLZ T1,77 / HLLM T1,STYCNP(P2)` -- it takes P and
	 * S, masks off I and X, and keeps the monitor's own Y, which is an
	 * ACCUMULATOR NUMBER and not a disk offset: COMMOD defines the in-core
	 * pointer as `POINT 0,T2,0`, and T2 is AC 3.  The 3 in the low digit here
	 * is that.  Two HOM images preserved inside crash dumps on the reference
	 * pack carry 5 -- AC 5, T4 -- and are otherwise identical; see
	 * docs/sources.md.  The right half is decoration, matched to the artifact
	 * rather than relied on.
	 */
	m.w[T10_HOM_CNP] = 0301400000003;
	m.w[T10_HOM_CKP] = 0171100000003;
	m.w[T10_HOM_CLP] = 0001700000003;
	m.w[T10_HOM_BPC] = m.bpc;
	m.w[T10_HOM_SPU] = m.spu;
	m.w[T10_HOM_SAT] = m.sat;
	m.w[T10_HOM_HMS] = m.home;
	m.w[T10_HOM_SWP] = m.swp;
	m.w[T10_HOM_BAD] = m.bad;
	m.w[T10_HOM_SUF] = m.sysufd;
	m.w[T10_HOM_PUF] = m.ufdblk[2]; /* HOMPUF: the PRINTR UFD, SPLPPN [3,3] */
	m.w[T10_HOM_CRS] = m.crash;
	m.w[T10_HOM_K4C] = m.k4c;
	m.w[T10_HOM_MFD] = m.mfd;
	/*
	 * HOMPT1 is a COPY of the MFD's first retrieval pointer, so that a
	 * program can reach the MFD without reading its RIB first.  The MFD
	 * below gets exactly one data pointer, over one cluster, so this is that
	 * pointer -- built the same way, at the same field positions the byte
	 * pointers above give.
	 *
	 * COMMOD warns that only the cluster address may be believed, because
	 * extending the MFD changes the count without anyone coming back here,
	 * and FILFND repeats the warning where it reads the MFD RIB instead.
	 */
	m.w[T10_HOM_PT1] = ((m.dirclu & 07777) << 24) | ((m.mfd / m.bpc) & 077777);
	/*
	 * SAT blocks in core.  ONCMOD's GETSIC defaults it to the SAT blocks per
	 * unit, and TRYHOM uses ZERO as its flag for "both home blocks are bad"
	 * -- so a structure that leaves it zero is one the monitor treats as
	 * damaged.
	 */
	m.w[T10_HOM_SIC] = m.spu;
	m.w[T10_HOM_SLB] = m.swap;
	m.w[T10_HOM_K4S] = m.nswap * m.wpb / 1024; /* blocks -> K words */
	/*
	 * And the volume label.  Without `TOPS-10` in HOMVSY the monitor says
	 * "foreign pack mounted (considered offline)" and never looks again --
	 * which is exactly what it said about the first structure this made.
	 */
	vol(&m.w[T10_HOM_VID], m.unitname);
	vol(&m.w[T10_HOM_OWN], "SYSTEM");
	vol(&m.w[T10_HOM_VSY], "TOPS-10");
	m.w[T10_BLK_COD] = T10_CODHOM;
	m.w[T10_BLK_SLF] = 1;
	if (wr(&m, 1) < 0)
		goto out;
	m.w[T10_BLK_SLF] = 012;
	if (wr(&m, 012) < 0)
		goto out;

	/*
	 * ---- the BAT blocks, one past each HOM block ----
	 * Empty: this has not scanned anything and has no bad regions to
	 * report, which is a different statement from having no opinion.  The
	 * monitor will not bring a unit up without them.
	 */
	zero(&m);
	t10_sixbit_pack_folded("BAT", &m.w[T10_BAT_NAM]);
	m.w[T10_BAT_FIR] = ((uint64_t)((-(int64_t)(T10_BLK_COD - T10_BAT_REG)) & 0777777) << 18) |
			   (uint64_t)T10_BAT_REG;
	m.w[T10_BLK_COD] = T10_CODBAT;
	m.w[T10_BLK_SLF] = 1 + T10_BAT_OFF;
	if (wr(&m, 1 + T10_BAT_OFF) < 0)
		goto out;
	m.w[T10_BLK_SLF] = 012 + T10_BAT_OFF;
	if (wr(&m, 012 + T10_BAT_OFF) < 0)
		goto out;

		/* clang-format off */
	/* The fence starts above this note rather than below it: the note is
	 * itself a comment in the position clang-format wants to re-indent, so
	 * leaving it outside meant the fence protected everything except the
	 * line explaining the fence.  The directive's own double indent is
	 * clang-format's -- it places that line before the fence takes effect,
	 * and putting it where it looks right makes the file unclean. */
	/*
	 * ---- the skeleton files ----
	 *
	 * REFRESH makes these, and a structure without them is one whose own SAT
	 * has no directory entry.  Each is a RIB, its data, and a REDUNDANT RIB
	 * IN A CLUSTER OF ITS OWN -- which is where REFSTR puts it, at the first
	 * block of a trailing cluster: on the reference pack SAT.SYS's RIB is at
	 * block 30 and its copy at 40, HOME.SYS's at 50 and 60.  (An ordinary
	 * file the MONITOR writes puts the copy immediately after the last data
	 * block instead -- INITIA.EXE, 52 blocks, has RIBs at offsets 0 and 53 --
	 * and write.c puts it at the end of the allocation so that a directory
	 * can grow into the blocks between.  Three conventions, all legal,
	 * because nothing points at a copy: it is found by reading.)
	 *
	 * RIBSIZ is REFSTR's CMPSIZ, exactly:
	 *
	 *      MOVE  T1,RIBALC+1(T4)   ;NUMBER OF CLUSTERS ALLOCATED
	 *      IMUL  T1,J              ;CONVERT TO BLOCKS
	 *      SUBI  T1,1              ;-1 FOR FIRST RIB
	 *      IMULI T1,BLKSIZ         ;TIMES WORDS PER BLOCK
	 *
	 * run BEFORE the second RIB is allocated, so it counts the clusters up to
	 * but not including the copy.  That reproduces all four of the reference
	 * pack's numbers to the word: SAT.SYS 11392, HOME.SYS 3712, BADBLK.SYS
	 * 1152, SWAP.SYS 4924032.
	 */
#define SKEL_SIZ(nclu_before) (((nclu_before) * m.bpc - 1) * m.wpb)
#define SKEL_ALC(nclu_before) (((nclu_before) + 1) * m.bpc)
	/* clang-format on */
	{
		uint64_t nam, ext, sys, ndcfab;

		t10_sixbit_pack_folded("SYS", &sys);
		ext = (sys >> 18) << 18;
		/* NDCFAB in REFSTR: "NO DELETE, NO CHANGE NAME, NO FAILSAFE
		 * BITS" -- and the bad-checksum bit, which is why none of these
		 * carries a retrieval-pointer checksum. */
		ndcfab = T10_RIP_NDL | T10_RIP_NFS | T10_RIP_ABC;

		/* HOME.SYS: its own RIB cluster, then the whole home area at the
		 * front of the unit, then the copy.  Block 0 is inside it, which
		 * is what makes HOME.SYS[1,4] the one file FILIO permits to do
		 * I/O to block 0. */
		nptr = 0;
		cl[nptr] = m.home / m.bpc;
		cnt[nptr++] = 1;
		cl[nptr] = 0;
		cnt[nptr++] = m.homeclu;
		cl[nptr] = m.home2 / m.bpc;
		cnt[nptr++] = 1;
		t10_sixbit_pack_folded("HOME", &nam);
		rib(&m, T10_SYSPPN, nam, ext, SKEL_SIZ(1 + m.homeclu),
		    SKEL_ALC(1 + m.homeclu), ndcfab, T10_SYRDPR, 0, m.sysufd, m.home, cl, cnt, nptr);
		if (wr(&m, m.home) < 0)
			goto out;
		m.w[T10_BLK_SLF] = m.home2;
		if (wr(&m, m.home2) < 0)
			goto out;

		/* SAT.SYS: its own RIB cluster, one cluster per SAT block, the
		 * copy.  The first data pointer being the RIB's own cluster is
		 * why every SAT walk here skips pointer zero. */
		nptr = 0;
		cl[nptr] = m.sat / m.bpc;
		cnt[nptr++] = 1;
		for (i = 0; i < m.spu; i++) {
			cl[nptr] = m.satblk / m.bpc + i;
			cnt[nptr++] = 1;
		}
		cl[nptr] = m.sat2 / m.bpc;
		cnt[nptr++] = 1;
		t10_sixbit_pack_folded("SAT", &nam);
		rib(&m, T10_SYSPPN, nam, ext, SKEL_SIZ(1 + m.spu), SKEL_ALC(1 + m.spu), ndcfab,
		    T10_SYRDPR, 0, m.sysufd, m.sat, cl, cnt, nptr);
		if (wr(&m, m.sat) < 0)
			goto out;
		m.w[T10_BLK_SLF] = m.sat2;
		if (wr(&m, m.sat2) < 0)
			goto out;

		/* BADBLK.SYS: a RIB and its copy and nothing between them.  This
		 * has scanned nothing, so it reports no bad regions -- which is
		 * a different statement from having no opinion, and is the same
		 * one the empty BAT blocks make. */
		nptr = 0;
		cl[nptr] = m.bad / m.bpc;
		cnt[nptr++] = 1;
		cl[nptr] = m.bad2 / m.bpc;
		cnt[nptr++] = 1;
		t10_sixbit_pack_folded("BADBLK", &nam);
		rib(&m, T10_SYSPPN, nam, ext, SKEL_SIZ(1), SKEL_ALC(1), ndcfab, T10_SYNRPR, 0,
		    m.sysufd, m.bad, cl, cnt, nptr);
		if (wr(&m, m.bad) < 0)
			goto out;
		m.w[T10_BLK_SLF] = m.bad2;
		if (wr(&m, m.bad2) < 0)
			goto out;

		/* SWAP.SYS: the swapping area as a file, so that the space the
		 * HOM block gives to swapping is also space the directory tree
		 * accounts for.  The cluster count is a twelve-bit field, so a
		 * long run needs more than one pointer. */
		nptr = 0;
		cl[nptr] = m.swp / m.bpc;
		cnt[nptr++] = 1;
		{
			uint64_t left = m.nswap / m.bpc, at = m.swap / m.bpc;

			while (left > 0 && nptr < 60) {
				uint64_t n = left > 07777 ? 07777 : left;

				cl[nptr] = at;
				cnt[nptr++] = n;
				at += n;
				left -= n;
			}
		}
		cl[nptr] = m.swp2 / m.bpc;
		cnt[nptr++] = 1;
		t10_sixbit_pack_folded("SWAP", &nam);
		rib(&m, T10_SYSPPN, nam, ext, SKEL_SIZ(1 + m.nswap / m.bpc),
		    SKEL_ALC(1 + m.nswap / m.bpc), ndcfab, T10_SYNRPR, 0, m.sysufd, m.swp, cl, cnt, nptr);
		if (wr(&m, m.swp) < 0)
			goto out;
		m.w[T10_BLK_SLF] = m.swp2;
		if (wr(&m, m.swp2) < 0)
			goto out;
	}
#undef SKEL_SIZ
#undef SKEL_ALC

	/*
	 * ---- CRASH.EXE, if it was asked for ----
	 *
	 * An ordinary file, which is what REFSTR makes it: FILDO of a block
	 * count, so the redundant RIB goes immediately after the last data block
	 * -- the reference pack's has its RIBs at 70 and 4171, with 4100 data
	 * blocks between -- and RIBSIZ is the size asked for rather than CMPSIZ's
	 * arithmetic.  SYNRPR is REFSTR's "PROTECTION TO PREVENT READING EXCEPT
	 * R 1".
	 *
	 * REFSTR also ORs RIPDMP into the status word, with the comment "SHOW
	 * THAT FILE NEED NOT BE CONTIGUOUS" -- but the reference pack's CRASH.EXE
	 * carries 260000, without it, so the artifact is followed here and the
	 * disagreement recorded rather than resolved.
	 */
	if (m.crash > 0) {
		uint64_t nam, ext, sys, n = (m.crashblk + 2 + m.bpc - 1) / m.bpc;

		t10_sixbit_pack_folded("CRASH", &nam);
		t10_sixbit_pack_folded("EXE", &sys);
		ext = (sys >> 18) << 18;
		nptr = 0;
		cl[nptr] = m.crash / m.bpc;
		cnt[nptr++] = n;
		rib(&m, T10_SYSPPN, nam, ext, m.crashblk * m.wpb, n * m.bpc,
		    T10_RIP_NDL | T10_RIP_NFS | T10_RIP_ABC, T10_SYNRPR, 0, m.sysufd, m.crash,
		    cl, cnt, nptr);
		if (wr(&m, m.crash) < 0)
			goto out;
		m.w[T10_BLK_SLF] = m.crash + m.crashblk + 1;
		if (wr(&m, m.crash + m.crashblk + 1) < 0)
			goto out;
	}

	/*
	 * ---- the skeleton UFDs ----
	 *
	 * All seven of them, in REFSTR's order, from the table at the top of this
	 * file.  The MFD lists itself first and then the rest, which is what
	 * REFSTR does ("PUT MFD IN ITSELF FIRST") and what the reference pack's
	 * MFD shows.
	 *
	 * A directory's redundant RIB goes at the END of its allocation rather
	 * than after its data, because write.c grows a directory into the blocks
	 * after its data and a copy sitting there would be overwritten.
	 */
	{
		uint64_t ufd, dnam, dext;
		unsigned e, k;

		/* What [1,4] lists, in the order the reference pack lists them. */
		struct {
			const char *name;
			const char *ext;
			uint64_t rib;
		} sysfile[5];

		unsigned nsys = 0;

		t10_sixbit_pack_folded("UFD", &ufd);
		ufd = (ufd >> 18) << 18;
		sysfile[nsys].name = "SAT";
		sysfile[nsys].ext = "SYS";
		sysfile[nsys++].rib = m.sat;
		sysfile[nsys].name = "HOME";
		sysfile[nsys].ext = "SYS";
		sysfile[nsys++].rib = m.home;
		sysfile[nsys].name = "SWAP";
		sysfile[nsys].ext = "SYS";
		sysfile[nsys++].rib = m.swp;
		sysfile[nsys].name = "BADBLK";
		sysfile[nsys].ext = "SYS";
		sysfile[nsys++].rib = m.bad;
		if (m.crash > 0) {
			sysfile[nsys].name = "CRASH";
			sysfile[nsys].ext = "EXE";
			sysfile[nsys++].rib = m.crash;
		}

		for (k = 0; k < MK_NUFD; k++) {
			uint64_t at = m.ufdblk[k], nblk = m.ufdclu[k] * m.bpc;
			uint64_t ppn = ((uint64_t)mk_ufd[k].proj << 18) | mk_ufd[k].prog;
			uint64_t siz = 0;

			/*
			 * A DIRECTORY'S RIBSIZ IS A WHOLE NUMBER OF BLOCKS.  Every
			 * directory on all three sample packs has one -- 48 UFDs and
			 * 273 SFDs, two monitor versions, no exception -- and the
			 * monitor rounds up to the block when it adds an entry of its
			 * own.  So the entry COUNT decides how many blocks, and the
			 * words between the last entry and the block's end are zero,
			 * which is what an unused slot is.  `dir_extend` keeps the
			 * same rule as the directory fills.
			 */
			if (k == 0)
				siz = 2 * MK_NUFD; /* the MFD lists every UFD */
			else if (k == 1)
				siz = 2 * nsys; /* [1,4] lists the skeleton files */
			if (siz > 0)
				siz = ((siz - 1) / m.wpb + 1) * m.wpb;
			nptr = 0;
			cl[nptr] = at / m.bpc;
			cnt[nptr++] = m.ufdclu[k];
			rib(&m, T10_MFDPPN, ppn, ufd, siz, nblk,
			    T10_RIP_DIR | T10_RIP_NDL | T10_RIP_NFS | T10_RIP_ABC, mk_ufd[k].prot,
			    T10_QTAINF, m.mfd, at, cl, cnt, nptr);
			if (wr(&m, at) < 0)
				goto out;
			m.w[T10_BLK_SLF] = at + nblk - 1;
			if (wr(&m, at + nblk - 1) < 0)
				goto out;

			zero(&m);
			if (k == 0)
				for (e = 0; e < MK_NUFD; e++) {
					m.w[2 * e] = ((uint64_t)mk_ufd[e].proj << 18) |
						     mk_ufd[e].prog;
					m.w[2 * e + 1] = ufd | (m.ufdblk[e] / m.bsc);
				}
			else if (k == 1)
				for (e = 0; e < nsys; e++) {
					uint64_t xe;

					t10_sixbit_pack_folded(sysfile[e].name, &dnam);
					t10_sixbit_pack_folded(sysfile[e].ext, &xe);
					dext = ((xe >> 18) << 18) | (sysfile[e].rib / m.bsc);
					m.w[2 * e] = dnam;
					m.w[2 * e + 1] = dext;
				}
			if (wr(&m, at + 1) < 0)
				goto out;
			for (i = 2; i < nblk - 1; i++) {
				zero(&m);
				if (wr(&m, at + i) < 0)
					goto out;
			}
		}
	}

	/* ---- the SAT itself, now that everything in use is known ---- */
	for (i = 0; i < m.spu; i++) {
		uint64_t b;

		zero(&m);
		for (b = 0; b < m.cps; b++) {
			uint64_t clu = i * m.cps + b;

			if (clu >= m.nclu)
				break;
			if (m.used[clu])
				m.w[b / 36] |= UINT64_C(1) << (35 - (b % 36));
		}
		if (wr(&m, m.satblk + i * m.bpc) < 0)
			goto out;
	}

	printf("%s: %llu blocks, %llu clusters of %llu, %llu SAT block%s\n", m.strname,
	       (unsigned long long)m.nblocks, (unsigned long long)m.nclu,
	       (unsigned long long)m.bpc, (unsigned long long)m.spu, m.spu == 1 ? "" : "s");
	printf("HOM at 1 and 10; HOME.SYS %llu, SAT.SYS %llu, BADBLK.SYS %llu, SWAP.SYS %llu\n",
	       (unsigned long long)m.home, (unsigned long long)m.sat, (unsigned long long)m.bad,
	       (unsigned long long)m.swp);
	printf("MFD at %llu, [1,4] at %llu\n", (unsigned long long)m.mfd,
	       (unsigned long long)m.sysufd);
	printf("swapping: %lluK words at block %llu\n",
	       (unsigned long long)(m.nswap * m.wpb / 1024), (unsigned long long)m.swap);
	rc = 0;
out:
	free(m.w);
	free(m.used);
	/* cmd_pack.c has checked this on its output since it was written -- "a
	 * deferred write error surfaces here, not at write()".  The same is true
	 * of every image this tool creates. */
	if (t10_image_close_checked(&m.im) < 0 && rc == 0) {
		fprintf(stderr, "t10fs mkfs: closing %s failed: %s -- the structure "
				"may be short\n",
			m.im.path, strerror(errno));
		rc = 1;
	}
	return rc;
}

/*
 * ---------------------------------------------------------------- mkboot ----
 *
 * `t10fs mkboot [-c sectors] [-u surfaces] target source`
 *
 * Make a structure SIMH will boot.  A mountable structure and a bootable one
 * are different things: the monitor finds the first by reading HOM blocks, and
 * the front end starts the second before any of that exists.
 *
 * SIMH's KS10 boot ROM (`boot_rom_dec` in pdp10_rp.c) is short enough to quote:
 *
 *      movei 2,1 / jsp 17,rdbl / movs 3,1000 / cain 3,sixbit /HOM/
 *   pg: skipn 2,1103        ; page of pointers
 *      halt .              ; inv ptr
 *      jsp 17,rdbl         ; read it
 *      skipn 2,1004        ; mon boot
 *      halt .              ; inv ptr
 *      jsp 17,rdbl         ; read it
 *      jrst 1000           ; start
 *
 * -- it reads block 1, checks for SIXBIT `HOM`, then follows TWO pointers: word
 * 0103 of the HOM block names a page of pointers, and word 4 of that page names
 * the code, which is read as 512 words to address 1000 and jumped to.
 *
 * THE POINTERS ARE PHYSICAL, which is the part that makes this its own command.
 * `rdbl` puts the low sixteen bits into RPDA (track and sector) and bits 24 and
 * up into RPDC (cylinder), so they are not block numbers and not compressed
 * file pointers -- they are a fourth addressing scheme, belonging to the drive
 * rather than the filesystem, and they need its geometry to read.  That is why
 * this takes sectors and surfaces, and why the defaults are an RP06's.
 *
 * WHAT IT COPIES, and why from another pack: the bootstrap is a program, and
 * this project does not have one to write.  So it copies the two regions the
 * ROM will read, to the same physical addresses, out of a structure that
 * already boots -- and then reserves those blocks in the target's SAT, because
 * nothing else knows they are special and `put` would otherwise give them away.
 */

#define MB_BOOTWORDS 512 /* `movei 3,176000 ;wd cnt 1P` -- one page */

static uint64_t
mb_logical(uint64_t phys, uint64_t sect, uint64_t surf)
{
	uint64_t cyl = phys >> 24;
	uint64_t da = phys & 0xFFFF;

	return ((cyl * surf) + ((da >> 8) & 0377)) * sect + (da & 0377);
}

int
cmd_mkboot(int argc, char **argv)
{
	const t10_pack *pk = t10_pack_for(T10_PACK_LE64);
	uint64_t sect = 20, surf = 19; /* an RP06 */
	uint64_t span = 400;	       /* blocks of boot area; see below */
	t10_image src, dst;
	t10_str st;
	uint64_t *w = NULL, ptr, page, code, i;
	uint64_t reserved[10][2];
	uint64_t fea, fes, k4c;
	unsigned wpb, nb, nres = 0;
	char err[T10_ERRSZ];
	int c, rc = 1, haveimg = 0, havestr = 0;

	memset(&src, 0, sizeof src);
	memset(&dst, 0, sizeof dst);
	memset(&st, 0, sizeof st);
	optind = 1;
	while ((c = getopt(argc, argv, "p:c:u:n:")) != -1) {
		switch (c) {
		case 'p':
			if ((pk = opt_pack(optarg)) == NULL)
				return 2;
			break;
		case 'c':
			if (parse_count(optarg, &sect) < 0 || sect == 0)
				return 2;
			break;
		case 'u':
			if (parse_count(optarg, &surf) < 0 || surf == 0)
				return 2;
			break;
		case 'n':
			if (parse_count(optarg, &span) < 0 || span == 0)
				return 2;
			break;
		default:
			goto usage;
		}
	}
	if (optind != argc - 2) {
	usage:
		fprintf(stderr,
			"usage: t10fs mkboot [-p packing] [-c sectors] [-u surfaces] "
			"target source\n"
			"  Copies the boot chain SIMH's ROM reads -- a page of pointers and\n"
			"  one page of code -- from a structure that already boots, to the\n"
			"  same PHYSICAL addresses on the target, and reserves those blocks.\n"
			"  -c/-u are the drive's sectors per track and surfaces per\n"
			"  cylinder; the defaults are an RP06's 20 and 19.\n"
			"  -n is how many blocks of boot area to copy (default 400).  It\n"
			"  is not derived from any field: the pointer page understates\n"
			"  what the bootstrap reads.\n"
			"  The target still needs a monitor: put one at [1,4]SYSTEM.EXE.\n");
		return 2;
	}

	if (t10_image_open(&src, argv[optind + 1], pk, 0, 0, err, sizeof err) < 0 ||
	    t10_image_open(&dst, argv[optind], pk, 0, 1, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs mkboot: %s\n", err);
		goto out;
	}
	haveimg = 1;
	wpb = src.wpb;
	nb = (MB_BOOTWORDS + wpb - 1) / wpb;
	if ((w = malloc((size_t)wpb * sizeof *w)) == NULL) {
		fprintf(stderr, "t10fs mkboot: out of memory\n");
		goto out;
	}

	/* HOM word 0103: the page of pointers, physically addressed. */
	if (t10_image_read_block(&src, 1, w, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs mkboot: %s\n", err);
		goto out;
	}
	ptr = w[0103];
	fea = w[0101];
	fes = w[0102];
	k4c = w[0105];
	if (ptr == 0) {
		fprintf(stderr, "t10fs mkboot: %s has no boot pointer in word 0103 of its HOM "
				"block, so it is not a structure SIMH boots\n",
			argv[optind + 1]);
		goto out;
	}
	page = mb_logical(ptr, sect, surf);

	/* Copy the pointer page, then read word 4 of it for the code. */
	for (i = 0; i < nb; i++) {
		if (t10_image_read_block(&src, page + i, w, err, sizeof err) < 0 ||
		    t10_image_write_block(&dst, page + i, w, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
	}
	if (t10_image_read_block(&src, page, w, err, sizeof err) < 0) {
		fprintf(stderr, "t10fs mkboot: %s\n", err);
		goto out;
	}
	if (w[4] == 0) {
		fprintf(stderr, "t10fs mkboot: the page of pointers has nothing in word 4\n");
		goto out;
	}
	code = mb_logical(w[4], sect, surf);
	/*
	 * EVERY address in the page, not just the one the ROM dereferences.
	 * The page is a table of pairs -- a physical address and, in the word
	 * after it, something that looks like a length -- and the code the ROM
	 * loads plainly uses the others to pull in the rest of itself: copying
	 * word 4's region alone produces a machine that starts the bootstrap
	 * and then sits there, which is worse than one that halts.
	 *
	 * The second word of each pair is NOT understood well enough to trust
	 * as a length, so this copies a page for each address, which is what
	 * the ROM does for the two it reads.  If a region is longer than that,
	 * this is not enough -- and that would show up as the same silence.
	 */
	/*
	 * COPY THE WHOLE BOOT AREA, not each region the pointer page names.
	 *
	 * Following the table exactly is what a careful reader would do, and it
	 * is not enough.  With every named region copied at its stated page
	 * count, the bootstrap ran seven thousand instructions identically to
	 * the reference and then jumped, through a pointer it computed to the
	 * SAME value, into memory that was empty here and held code there.  The
	 * area is simply bigger than the table describes -- the loaded code
	 * reads more of it than the entries account for.
	 *
	 * So this copies a contiguous span.  The extent is NOT derived from any
	 * field, and saying so is the honest thing: it is a span wide enough to
	 * cover what the reference pack uses, and `-n` exists because a pack
	 * whose boot area is larger would need more.  A structure that boots is
	 * the test; there is no field here to be faithful to.
	 */
	{
		uint64_t at = page < fea && page ? page : fea ? fea
							      : page;
		uint64_t j;

		for (j = 0; j < span; j++) {
			if (t10_image_read_block(&src, at + j, w, err, sizeof err) < 0 ||
			    t10_image_write_block(&dst, at + j, w, err, sizeof err) < 0) {
				fprintf(stderr, "t10fs mkboot: %s\n", err);
				goto out;
			}
		}
		reserved[nres][0] = at;
		reserved[nres][1] = span;
		nres++;
		if (t10_image_read_block(&src, page, w, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
	}

	/*
	 * THE FRONT-END FILE.  COMMOD names the words either side of the boot
	 * pointer for what they are on this machine:
	 *
	 *   HOMFEA==:101   FE-FILE ADDRESS FOR KS10
	 *   HOMFES==:102   FE-FILE LENGTH FOR KS10
	 *   HOMTCS==:103   TRACK/CYL/SECTOR FOR KS10
	 *   HOMK4C==:105
	 *
	 * -- so the pointer this was already copying is only one of a set, and
	 * the KS10's front end has a file of its own.  HOMFEA is a plain
	 * LOGICAL block (735437 octal is 245407, well inside the pack) and
	 * HOMFES is its length in blocks, unlike HOMTCS beside it, which is
	 * physical.  Two addressing schemes in adjacent words.
	 */
	/* And the pointers themselves, into both of the target's HOM blocks. */
	for (i = 0; i < 2; i++) {
		uint64_t at = i ? 012 : 1;

		if (t10_image_read_block(&dst, at, w, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
		w[0103] = ptr;
		w[0101] = fea;
		w[0102] = fes;
		w[0105] = k4c;
		if (t10_image_write_block(&dst, at, w, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
	}
	if (t10_image_close_checked(&dst) < 0) {
		fprintf(stderr, "t10fs mkboot: closing the target failed: %s -- the "
				"boot area may be short\n",
			strerror(errno));
		goto out;
	}
	haveimg = 0;

	/* Reserve them, or the next `put` gives the bootstrap away. */
	{
		char *paths[1];

		paths[0] = argv[optind];
		if (t10_str_open(&st, paths, 1, pk, 0, 1, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
		havestr = 1;
		if (t10_wr_reserve(&st, 0, page, nb, err, sizeof err) < 0) {
			fprintf(stderr, "t10fs mkboot: %s\n", err);
			goto out;
		}
		for (i = 0; i < nres; i++)
			if (t10_wr_reserve(&st, 0, reserved[i][0], reserved[i][1], err,
					   sizeof err) < 0) {
				fprintf(stderr, "t10fs mkboot: %s\n", err);
				goto out;
			}
	}

	printf("boot chain copied: pointers at block %llu, code at block %llu\n",
	       (unsigned long long)page, (unsigned long long)code);
	printf("boot area: %llu blocks copied and reserved\n", (unsigned long long)span);
	printf("HOM word 0103 = %012llo; the target still needs [1,4]SYSTEM.EXE\n",
	       (unsigned long long)ptr);
	rc = 0;
out:
	free(w);
	if (havestr)
		t10_str_close(&st);
	if (haveimg)
		t10_image_close(&dst);
	t10_image_close(&src);
	return rc;
}
