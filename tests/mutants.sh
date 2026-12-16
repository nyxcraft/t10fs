#!/bin/sh
# Mutation testing: break the code on purpose and require the suite to notice.
#
# A test that has never failed is not evidence.  s5fs shipped three tests that
# passed for the wrong reason -- one vacuous, one misreading a sanitizer's exit
# code, one baking in a timezone -- and none of them was found by reading it.
# The rule inherited here is: a regression test tied to a real bug is verified
# against the broken code at the time it is written, and every other test earns
# its place by having a mutant that kills it.
#
# Each mutation below is a one-line edit that still compiles.  For each, this
# script rebuilds and asserts that a SPECIFIC named check fails.  A mutant that
# the suite survives is the finding: it means that check is decoration.
#
# Usage:  sh tests/mutants.sh          (normal build)
#         sh tests/mutants.sh -s       (sanitized build; slower, catches more)
#
# Not part of `make test`: it rebuilds the tree several times, and it is a tool
# for whoever is editing the tests rather than a gate on every commit.

set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SAN=0
[ "${1:-}" = "-s" ] && SAN=1

CFLAGS_N="-std=c99 -O2 -Wall -Wextra -pedantic"
CFLAGS_S="-std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"
CFLAGS=$([ $SAN -eq 1 ] && echo "$CFLAGS_S" || echo "$CFLAGS_N")

W=$(mktemp -d) || exit 2
trap 'rm -rf "$W"' EXIT
killed=0; survived=0

# mutate <name> <file> <sed script> <check that must fail>
mutate() {
	name=$1; file=$2; script=$3; want=$4

	rm -rf "$W/t"
	mkdir -p "$W/t"
	cp -R "$ROOT/src" "$ROOT/tests" "$W/t/" || exit 2
	mkdir -p "$W/t/bin"
	sed "$script" "$W/t/src/$file" > "$W/t/src/$file.new" || exit 2
	if cmp -s "$W/t/src/$file" "$W/t/src/$file.new"; then
		printf '  ERROR  %-34s mutation did not apply (code changed?)\n' "$name"
		survived=$((survived + 1))
		return
	fi
	mv "$W/t/src/$file.new" "$W/t/src/$file"

	# shellcheck disable=SC2086
	if ! cc $CFLAGS -D_FILE_OFFSET_BITS=64 -o "$W/t/bin/t10fs" "$W"/t/src/*.c 2>"$W/cc.log"; then
		printf '  ERROR  %-34s mutant does not compile\n' "$name"
		survived=$((survived + 1))
		return
	fi

	out=$(cd "$W/t" && T10=./bin/t10fs \
	      ASAN_OPTIONS=detect_leaks=0:abort_on_error=1 \
	      UBSAN_OPTIONS=halt_on_error=1:abort_on_error=1 \
	      sh tests/run.sh 2>&1)
	#
	# -F, and no `.*`: A CHECK NAME IS TEXT, NOT A PATTERN.  `no()` prints the
	# name immediately after "FAIL ", so a literal search is exact -- and the
	# regex this used to be got "[1,4] lists the four files" wrong, because as
	# a regex the brackets are a character class matching one of `1 , 4`.  The
	# mutant really had been killed; the harness said SURVIVED and made a
	# working check look like decoration.  run.sh has the same trap with
	# ${var##pattern} and the same answer.
	#
	# Some check names are indented for readability in the suite's output, so
	# both sides get their leading blanks squeezed before the literal compare.
	needle="FAIL $(printf '%s' "$want" | sed 's/^ *//')"
	if printf '%s\n' "$out" | sed 's/^ *FAIL  */FAIL /' | grep -qF "$needle"; then
		printf '  killed %-34s by: %s\n' "$name" "$want"
		killed=$((killed + 1))
	else
		printf '  SURVIVED %-32s expected "%s" to fail -- that check is decoration\n' "$name" "$want"
		survived=$((survived + 1))
	fi
}

echo "t10fs mutation tests ($([ $SAN -eq 1 ] && echo sanitized || echo normal) build)"

# The bottom layer.  If a word does not come back out as it went in, everything
# above it is built on sand -- so this is the mutation that matters most.
mutate "le64 put byte order" t10pack.c \
	's|p\[k\] = (uint8_t)(w >> (8 \* k));|p[k] = (uint8_t)(w >> (8 * (7 - k)));|' \
	"repack le64->le64 byte-identical"

# Note for whoever extends this list: `for (k = 4; k >= 0; k--)` here is an
# EQUIVALENT mutant, not a gap.  Reading only the low five bytes and masking to
# 36 bits gives the same word as reading eight and masking, so no test can
# distinguish it.  It was tried, and it is recorded rather than left for the
# next person to rediscover.
mutate "le64 get reads big-endian" t10pack.c \
	's|for (k = 7; k >= 0; k--)|for (k = 0; k <= 7; k++)|' \
	"repack le64->le64 byte-identical"

mutate "core packing loses bits 32-35" t10pack.c \
	's|p\[4\] = (uint8_t)(w \& 0x0Fu);|p[4] = 0;|' \
	"repack le64->core->le64 byte-identical"

# The shared byte is the whole difficulty of a multi-word group: word 0 owns the
# high nibble of byte 4 and word 1 owns the low one, so put() must read before it
# writes.  Clobbering instead of merging loses half of one word per group.
# The merge in the FIRST word's put() is an EQUIVALENT mutation and was tried:
# t10_put_words always writes word 1 straight after word 0, and word 1's put()
# rewrites the low nibble anyway, so preserving it in word 0's put() is never
# observable.  It is kept because it is correct under any call order and costs
# nothing -- but no test can kill it, and that is recorded here rather than left
# to be rediscovered.  The SECOND word's merge is a different matter: it runs
# last, so clobbering there destroys bits 32-35 of word 0.
mutate "dbd9 clobbers the shared byte" t10pack.c \
	's|b\[4\] = (uint8_t)((b\[4\] \& 0xF0u) \| (uint8_t)(w >> 32));|b[4] = (uint8_t)(w >> 32);|' \
	"repack le64->dbd9->le64 byte-identical"

mutate "dbd9 second word misaligned" t10pack.c \
	's|return ((((uint64_t)b\[4\] \& 0x0Fu) << 32)|return ((((uint64_t)b[4] \& 0x0Fu) << 28)|' \
	"repack le64->dbd9->le64 byte-identical"

# Refusal, not truncation.  This is the s5fs bug that produced two directory
# entries that looked distinct and were not.
mutate "sixbit truncates instead of refusing" t10text.c \
	's|if (n > T10_SIXBIT_CHARS) /\* refuse; never truncate \*/|if (0)|' \
	"sixbit refuses a 7-character name"

# Bounds.  A count that comes off a disk or a command line and is used as an
# index without being checked is the whole reason `make test-san` exists.
mutate "dump word window unclamped" cmd_dump.c \
	's|if (wcount == 0 \|\| wfirst + wcount > im.wpb)|if (wcount == 0)|' \
	"dump -w/-n is clamped to the block"

mutate "poke writes what fits before failing" cmd_word.c \
	's|if (blk >= im.nblocks \|\| nvals > (im.nblocks - blk) \* im.wpb - word) {|if (0) {|' \
	"poke past the end is all-or-nothing"

# A tool that destroys data while reporting success.
mutate "repack ignores infile == outfile" cmd_pack.c \
	's|return sa.st_dev == sb.st_dev \&\& sa.st_ino == sb.st_ino;|return 0;|' \
	"repack refuses infile == outfile"

mutate "repack clobbers without -f" cmd_pack.c \
	's|if (!force \&\& access(outpath, F_OK) == 0) {|if (0) {|' \
	"repack will not clobber"

# The structure layer.  Every one of these is a mistake that was actually made
# while writing it, or one the monitor source explicitly warns against.
mutate "retrieval ptr tests RIPNUB" structure.c \
	's|if (cnt == 0)|if (w[i] \& T10_RIP_NUB)|' \
	"cat reads a file end to end"

mutate "SAT counts the RIB pointer" structure.c \
	's%if (seq == 0)%if (0)%' \
	"SAT free-space accounting"

mutate "SAT words-per-block off by one" structure.c \
	's|st->wps = t / 36 + 1;|st->wps = t / 36;|' \
	"SAT free-space accounting"

mutate "SAT bits read from the wrong end" structure.c \
	's|if (!((w\[i\] >> (T10_WORD_BITS - 1 - b)) \& 1))|if (!((w[i] >> b) \& 1))|' \
	"SAT free-space accounting"

# `b = cup * st->bsc` is an EQUIVALENT mutant and was tried: a compressed file
# pointer is only distinct from its super-cluster remainder when it names a unit
# other than this one, and multi-unit structures are refused.  Confusing the
# super-cluster size with the cluster size IS observable -- but only on a
# structure where they differ, which no real one seen so far does.  The fixture
# sets them apart for exactly this reason.
mutate "CUP scaled by cluster, not supercluster" structure.c \
	's|b = sc \* st->bsc;|b = sc * st->bpc;|' \
	"ls lists a UFD"

mutate "RIB chain cycle guard removed" structure.c \
	's%if (seen\[k\].unit == rib.unit \&\& seen\[k\].blk == rib.blk) {%if (0) {%' \
	"a self-referential RIB chain is reported as a loop"

mutate "short file read reported as success" structure.c \
	's|if (c.got < maxw) {|if (0) {|' \
	"a directory longer than its data is refused"

# NOTE the % delimiter: this replacement contains `||`, which would end an
# s|...|...| expression early.
# Multi-unit.  Each of these is a way of confusing the three address encodings,
# and every one of them is invisible on a single-unit structure.
mutate "unit-change pointer ignored" structure.c \
	's|unit = to;|;|' \
	"a file whose data is on the other unit"

mutate "CUP unit dropped" structure.c \
	's|uint64_t unit = cup / st->scu;|uint64_t unit = 0;|' \
	"a directory whose RIB is on unit 1"

# The redundant RIB copy.  Skipping only the primary reads the copy as data,
# and every byte after it is wrong -- found on a multi-RIB file that TOPS-10
# itself created, under an emulator, for exactly this purpose.
mutate "redundant RIB copy read as data" structure.c \
	's%if (is_own_rib(c, c->buf)) /\* primary or redundant: not data \*/%if (0)%' \
	"cat reads a file end to end"

# The identity test is three fields deep on purpose.  Removing any ONE of them
# is not observable without a contrived fixture -- a data block would have to
# match the other two by accident -- so the mutation neutralises the whole test
# down to CODRIB alone, which is the mistake worth guarding against.
mutate "RIB identity matched on CODRIB alone" structure.c \
	's%== T10_CODRIB \&\& w\[T10_RIB_NAM\] == c->nam \&\&%== T10_CODRIB \&\& 1 \&\& 1 \|\|%' \
	"cat reads a file end to end"

mutate "RIBXRA read as a block number" structure.c \
	's%uint64_t cluster = xra \& ((UINT64_C(1) << T10_XRA_ADDR_S) - 1);%uint64_t cluster = xra;%' \
	"a RIB chain that crosses units"

mutate "RIBXRA unit field ignored" structure.c \
	's%unsigned unit = (unsigned)((xra >> T10_XRA_UNIT_P) \& ((1u << T10_XRA_UNIT_S) - 1));%unsigned unit = 0;%' \
	"a RIB chain that crosses units"

mutate "CUP block 0 accepted" structure.c \
	's%if (sc == 0) {%if (0) {%' \
	"a CUP resolving to block 0 is refused"

mutate "unit sizes taken from unit 0" structure.c \
	's%if (b >= st->units\[unit\].nblocks) {%if (b >= st->nblocks) {%' \
	"a pointer past the smaller unit is bounded by that unit"

mutate "SAT skips a RIB pointer per unit" structure.c \
	's%if (seq == 0)%if (seq == 0 || c->nsat == 0)%' \
	"the SAT is summed over both units"

mutate "duplicate units accepted" structure.c \
	's|if (st->units\[lun\].present) {|if (0) {|' \
	"the same unit twice is refused"

mutate "units of other structures accepted" structure.c \
	's|if (st->units\[i\].present \&\& strcmp(st->units\[i\].strname, st->strname) != 0) {|if (0) {|' \
	"a unit of another structure is refused"

mutate "short file refused instead of read" structure.c \
	's%st->units\[i\].missing = st->nblocks >%if (st->nblocks > st->units[i].im.nblocks) goto fail; st->units[i].missing = st->nblocks >%' \
	"a short file still reads"

mutate "short file not reported" structure.c \
	's%? st->nblocks - st->units\[i\].im.nblocks%? 0%' \
	"info reports the missing blocks"

# Sub-file directories.
mutate "SFD found by name, ignoring the extension" cmd_fs.c \
	's%r = t10_dir_lookup(st, at, d->sfd\[i\], ext, \&e, err, sizeof err);%r = t10_dir_lookup_name(st, at, d->sfd[i], \&e, err, sizeof err);%' \
	"an SFD lists its contents"

mutate "a non-directory walked as an SFD" cmd_fs.c \
	's%if (!rb.isdir) {%if (0) {%' \
	"a non-directory named .SFD is refused"

mutate "SFD nesting unbounded" cmd_fs.c \
	's%if (d->nsfd == T10_MAXLVL) {%if (0) {%' \
	"SFD nesting is bounded"

mutate "PPN parsed as decimal" util.c \
	's%parse_u64_base(s, 8, &v)%parse_u64_base(s, 10, \&v)%' \
	"PPN 9 is not octal"

# The checker.  Its whole value is being able to FAIL, so every check it makes
# has a mutant that removes it.
mutate "check: no directory cycle guard" cmd_check.c \
	's%if (isdir \&\& seen_dir(c, unit, blk)) {%if (0) {%' \
	"the MFD naming itself is walked once"

mutate "check: cross-linked blocks ignored" cmd_check.c \
	's%if (c->claimed\[unit\]\[blk\]) {%if (0) {%' \
	"check catches cross-linked blocks"

# The SAT disagreement is now reported against the FILE that owns the cluster,
# the way DSKRAT reports it, so the mutation targets that test rather than the
# summary loop.
# The DETECTION lives in the summary sweep, and the per-file LISTING lives in
# claim().  They are separate mutants because they are separate code: with only
# the first, breaking the listing still leaves the summary line -- which says
# "not marked in the SAT" too -- and the mutant survives.  It did.
mutate "check: SAT never held against the files" cmd_check.c \
	's|if (anyclaim && !c.satbits\[u\]\[cl\])|if (0)|' \
	"check catches a used cluster marked free"

mutate "check: SAT damage not attributed to a file" cmd_check.c \
	's|if (c->satbits\[unit\] && !c->satbits\[unit\]\[blk / c->bpc\] && blk % c->bpc == 0)|if (0)|' \
	"the per-cluster SAT listing stops at ten"

# ...and the cap itself, which only a structure with more damage than the cap
# can show.  Without it a wiped SAT prints a line per cluster of every file.
mutate "check: per-cluster SAT listing uncapped" cmd_check.c \
	's|if (++c->satlost <= CK_MAXSAT)|if (++c->satlost, 1)|' \
	"the per-cluster SAT listing stops at ten"

mutate "check: RIBALC not compared" cmd_check.c \
	's%if (alc != (uint64_t)claimed)%if (0)%' \
	"check catches RIBALC disagreeing with the pointers"

mutate "check: RIB name not compared" cmd_check.c \
	's%if (w\[T10_RIB_NAM\] != nam)%if (0)%' \
	"check catches a RIB naming a different file"

mutate "check: HOM copies not compared" cmd_check.c \
	's%if (ndiff)%if (0)%' \
	"check catches a corrupt redundant HOM block"

# Found by the corruption fuzzer, not by anybody's imagination: wps comes out of
# four HOM words and a block holds 128.  Both readers computed it and neither
# bounded it.
mutate "SAT width not bounded by the block" structure.c \
	's|if (st->wps > wpb) {|if (0) {|' \
	"a SAT wider than a block is refused, not read"

mutate "check: SAT width not bounded by the block" cmd_check.c \
	's|if (c->wps > c->wpb) {|if (0) {|' \
	"check says so too, in its own code"

mutate "unit-change pointer not bounded" structure.c \
	's|if (to >= st->nunits) {|if (0) {|' \
	"a unit-change pointer past the last unit is refused"

# ---- the writer.  Every one of these makes a file that still LOOKS fine to
# ---- something; the named check is the one that can tell.
mutate "write: the checksum is not folded" write.c \
	's|if (!first)|if (0)|' \
	"checksum folds the carry back"

mutate "write: SAT bits not set when allocating" write.c \
	's|for (i = 0; i < nclu; i++)|for (i = 0; i < 0; i++)|' \
	"and the structure still checks clean"

mutate "write: delete does not free the clusters" write.c \
	's|sat_set(s, cluster + i, 0);|;|' \
	"the SAT is back where it started"

mutate "write: RIB not placed at a super cluster" write.c \
	's|if ((c \* st->bpc) % st->bsc != 0)|if (0)|' \
	"a RIB is placed at a super cluster boundary"

mutate "write: no redundant RIB" write.c \
	's@if (span_block(&r, st->bpc, s, sb - 1, &bu, &bb) < 0)@if (1)@' \
	"and so does the redundant copy at the end of the allocation"

mutate "write: no unit-change pointer in a new RIB" write.c \
	's@w\[i++\] = T10_RIP_NUB | (uint64_t)cur;@;@' \
	"a written RIB opens with a unit-change pointer"

mutate "write: RIBALC does not count the RIBs" write.c \
	's|r.alc += r.ex\[u\].n \* st->bpc;|r.alc += r.ex[u].n * st->bpc - 2;|' \
	"and the structure still checks clean"

mutate "check: retrieval checksums not verified" cmd_check.c \
	's|if (have && got != 0 && cksum(c, d\[0\]) != got)|if (0)|' \
	"check catches a wrong retrieval pointer checksum"

# ---- the file commands and the shell
mutate "rename: only the primary RIB" write.c \
	's|for (i = 0; i < f.n; i++) {|for (i = 0; i < 1; i++) {|' \
	"the redundant RIB was renamed too"

mutate "rename: RIBPPN left behind" write.c \
	's|w\[T10_RIB_PPN\] = dstppn;|;|' \
	"RIBPPN followed the move"

mutate "rename: the old entry is not cleared" write.c \
	's|if (slot_write(st, &src.hit, 0, 0, err, errsz) < 0)|if (0)|' \
	"and not here"

mutate "rename: a taken name is overwritten" write.c \
	's|if (dst.hit.found) {|if (0) {|' \
	"mv onto an existing name is refused"

mutate "directory slack: RIBSIZ not extended" write.c \
	's|w\[T10_RIB_SIZ\] = newsiz;|;|' \
	"the file is there"

mutate "directory slack: bounds not checked" write.c \
	's|if (!c.found \|\| newsiz > c.nblk \* wpb) {|if (0) {|' \
	"and a grown UFD checks clean"

mutate "shell: writes without -w" cmd_shell.c \
	's|if (s->writable)|if (1)|' \
	"the shell refuses to write without -w"

mutate "cp: copies the RIB instead of making one" cmd_file.c \
	's|if (rc2.got != rb.siz) {|if (0) {|' \
	"cp refuses a truncated file"

# ---- the magtape container
mutate "tape: the trailing length is not checked" tape.c \
	's|else if ((t->tail \& TAP_LEN) != t->len)|else if (0)|' \
	"a length disagreement is reported"

mutate "tape: a tape mark read as a record" tape.c \
	's|if (v == TAP_MARK) {|if (0) {|' \
	"the tape framing is read"

# ---- BACKUP save sets
mutate "saveset: the checksum is not rotated" cmd_saveset.c \
	's|t = ((t << 1) \| (t >> 35)) \& T10_WORD_MASK;|;|' \
	"a correct checksum is reproduced"

mutate "saveset: the stored checksum is summed in" cmd_saveset.c \
	's|(i == BK_G_CHK ? 0 : w\[i\])|w[i]|' \
	"a correct checksum is reproduced"

mutate "saveset: GF\$NCH ignored" cmd_saveset.c \
	's|if (!(flag \& BK_GF_NCH)) {|if (1) {|' \
	"the save set lists its file"

mutate "saveset: overhead not skipped before the data" cmd_saveset.c \
	's|write_data(s, area + lnd, siz)|write_data(s, area, siz)|' \
	"a saved file extracts"

mutate "saveset: a record of the wrong size is decoded anyway" cmd_saveset.c \
	's|if (s.tp.len != t10_pack_bytes(s.pk, s.nw)) {|if (0) {|' \
	"a tape that is not a save set is refused"

mutate "tape: the framing forgets the pad" tape.c \
	's|(long)(t->len + (t->len \& 1))|(long)(t->len)|' \
	"an odd-length record is padded, not miscounted"

# ---- writing a save set
mutate "save: no checksum written" cmd_save.c \
	's|s->w\[BK_G_CHK\] = bk_checksum(s->w, BK_RECLEN);|;|' \
	"and every one of them verifies"

mutate "save: A\$FHLN claims the new format" cmd_save.c \
	's|a\[i + 1 + BK_A_FHLN\] = 0;|a[i + 1 + BK_A_FHLN] = 30;|' \
	"A\$FHLN is zero, so BACKUP takes the old-format path"

mutate "save: G\$LND does not count the overhead" cmd_save.c \
	's|s->w\[BK_G_LND\] = lnd;|s->w[BK_G_LND] = 0;|' \
	"and a file comes back byte-identical"

mutate "save: a sub-block length is short by one" cmd_save.c \
	's|w\[0\] = ((uint64_t)type << 18) \| (n + 1);|w[0] = ((uint64_t)type << 18) \| n;|' \
	"with the names they had"

mutate "save: no end-of-file flag" cmd_save.c \
	's|flag \|= BK_GF_EOF;|;|' \
	"a one-record file is flagged both first and last"

# ---- the creation date and protection
mutate "date: month treated as 0-based" write.c \
	's|((y \* 12 + (tm->tm_mon + 1)) \* 31)|((y * 12 + tm->tm_mon) * 31)|' \
	"a written file carries today's date"

mutate "date: the epoch is 1970" write.c \
	's|tm->tm_year + 1900 - 1964|tm->tm_year + 1900 - 1970|' \
	"a written file carries today's date"

mutate "date: high three bits not duplicated" write.c \
	's|\*extrh = (d \& 077777) \| ((d >> 12) << 15);|*extrh = (d \& 077777);|' \
	"the high three date bits are duplicated, as a real RIB has them"

mutate "date: RIBPRV keeps no date" write.c \
	's|((mins \& 03777) << 12) \| (d \& 07777)|((mins \& 03777) << 12)|' \
	"and the low twelve bits of it are in RIBPRV too"

mutate "put: no protection written" cmd_write.c \
	's|uint64_t prot = T10_PRVFIL;|uint64_t prot = 0;|' \
	"and a protection of 057, not 000"

mutate "rename: the date is overwritten with the extension" write.c \
	's|w\[T10_RIB_EXT\] = (T10_LH(newext) << 18) \| T10_RH(w\[T10_RIB_EXT\]);|w[T10_RIB_EXT] = T10_LH(newext) << 18;|' \
	"a rename keeps the date"

mutate "date: RIBTIM epoch is the Unix one" write.c \
	's|(uint64_t)(now / 86400) + 40587|(uint64_t)(now / 86400)|' \
	"RIBTIM is today, counted from 17 November 1858"

mutate "write: RIBXRA left zero, so the chain has no link" write.c \
	's@w\[T10_RIB_XRA\] = s + 1 < r->nspan ? xra_for(r, st->bpc, s + 1) : 0;@w[T10_RIB_XRA] = 0;@' \
	"  and the whole file reads back byte for byte"

mutate "write: RIBXRA holds a block, not a cluster" write.c \
	's@((uint64_t)unit << T10_XRA_UNIT_P) | (blk / bpc);@((uint64_t)unit << T10_XRA_UNIT_P) | blk;@' \
	"  and that block really is a RIB of this file"

mutate "write: RIBXRA without the extended bit" write.c \
	's|return T10_XRA_EXT |return 0 * T10_XRA_EXT |' \
	"  and its RIBXRA has the extended bit set"

mutate "write: RIBFLR counts allocation, not data blocks" write.c \
	's@r->flr\[s\] = r->flr\[s - 1\] + span_blocks(r, st->bpc, s - 1) - 2;@r->flr[s] = r->flr[s - 1] + span_blocks(r, st->bpc, s - 1);@' \
	"  and the extended RIB RIBFLR equals span 0 data blocks"

mutate "write: every RIB in the chain claims to be the prime one" write.c \
	's|w\[T10_RIB_FLR\] = r->flr\[s\];|w[T10_RIB_FLR] = 0;|' \
	"  and the extended RIB RIBFLR equals span 0 data blocks"

mutate "write: a span costs no blocks, so the file comes out short" write.c \
	's|nclu = (datablks + 2 \* nspan + st->bpc - 1) / st->bpc;|nclu = (datablks + 2 + st->bpc - 1) / st->bpc;|' \
	"  and the whole file reads back byte for byte"

mutate "write: the extent limit is back to a chosen number" write.c \
	's|#define WR_PTRPERRIB (T10_RIB_NPTR - 1 - (T10_MAXUNIT - 1))|#define WR_PTRPERRIB 4|' \
	"a file needing more extents than the old limit is written"

mutate "write: no unit-change pointer when the unit changes" write.c \
	's|if (r->ex\[k\].unit != cur) {|if (0) {|' \
	"its RIB carries a second unit-change pointer, for unit 1"

mutate "write: every pointer gets the first extent's checksum" write.c \
	's|uint64_t j = at ? at : 1;|uint64_t j = 1;|' \
	"and no block of it is double-claimed or unmarked"

mutate "write: extents laid out as one run from the first block" write.c \
	's@\*blk = r->ex\[k\].clu \* bpc + j;@*blk = r->ex[r->span[s]].clu * bpc + j;@' \
	"and it reads back byte for byte"

mutate "delete: only the first unit's clusters are freed" write.c \
	's|struct sat \*s = satset_get(f->ss, unit, f->err, f->errsz);|struct sat *s = satset_get(f->ss, 0, f->err, f->errsz);|' \
	"and none after the delete either"

mutate "write: a later extent must also start a super cluster" write.c \
	's|sat_alloc_run(sp, left, r->nex == 0, at|sat_alloc_run(sp, left, 1, at|' \
	"a file is placed in extents that do not all start a super cluster"

mutate "put: -m ignored, always the default" cmd_write.c \
	's|if (opt_prot(optarg, &prot, who) < 0)|if (0)|' \
	"put -m sets the protection"

mutate "cp: the copy is given the default protection" cmd_file.c \
	's|(rb.prv >> 27) & 0777|T10_PRVFIL|' \
	"and cp keeps the protection the original had"

mutate "put: -m read as decimal" cmd_write.c \
	's|v = strtoul(s, &end, 8);|v = strtoul(s, \&end, 10);|' \
	"put -m sets the protection"

mutate "write: a UFD protected like a data file" cmd_write.c \
	's|parentppn, prot = T10_PRVUFD;|parentppn, prot = T10_PRVFIL;|' \
	"a UFD gets PRVUFD, not the file default"

mutate "write: RIPABC clear on a directory" write.c \
	's|T10_RIP_NCK, prot|T10_RIP_DIR, prot|' \
	"and RIPABC with it: a directory's checksums go stale by design"

mutate "write: a UFD with a quota of no blocks" write.c \
	's|r.qta = T10_QTAINF;|r.qta = 0;|' \
	"a UFD gets the unlimited quota in both words"

mutate "write: an SFD given a UFD's quota" write.c \
	's@ && ppn == ((UINT64_C(1) << 18) | 1))@)@' \
	"and has no quota, because only a UFD has one"

mutate "mkfs: the MFD left with no protection" cmd_mkfs.c \
	's|{01, 01, T10_MFDPRV,|{01, 01, 0,|' \
	"the MFD carries MFDPRV"

mutate "mkfs: SAT.SYS left with no protection" cmd_mkfs.c \
	's|T10_SYRDPR, 0, m.sysufd, m.sat|0, 0, m.sysufd, m.sat|' \
	"SAT.SYS carries SYRDPR"

mutate "write: RIBEST left zero, which the monitor reads" write.c \
	's|w\[T10_RIB_EST\] = r->est;|;|' \
	"RIBEST carries the length in blocks"

mutate "date: RIBAUT is not written" write.c \
	's|w\[T10_RIB_AUT\] = r->ppn;|;|' \
	"RIBAUT is the directory the file went into"

# ---- making directories, and the stale-block bug the monitor found
mutate "create: only the blocks the data fills are written" write.c \
	's|for (j = 1; j + 1 < sb; j++, nwr++) {|for (j = 1; j + 1 < sb \&\& nwr < datablks; j++, nwr++) {|' \
	"and the SPARE block was cleared, not left as it was"

# Growth hides this one: without the floor the first put GROWS the directory and
# succeeds, so "a new UFD can receive a file" stays green.  What it cannot hide is
# the directory changing size to do it.
mutate "mkdir: a directory is born with no room for an entry" write.c \
	's|if (datablks < minblks)|if (0)|' \
	"and the room was already there -- the first file did not grow it"

mutate "mkdir: RIPDIR not set" write.c \
	's|T10_RIP_NCK, prot, NULL|T10_RIP_ABC, prot, NULL|' \
	"RIPDIR is set in its RIB"

mutate "mkdir: a UFD is entered under its SIXBIT name" cmd_write.c \
	's|ribnam = nam = d.ppn;|ribnam = nam = 0;|' \
	"and the MFD lists it"

# ---- creating a structure
mutate "mkfs: SAT blocks per unit off by one" cmd_mkfs.c \
	's|m.nclu / (MK_MXSADA \* 36) + 1|m.nclu / (MK_MXSADA * 36)|' \
	"a small unit wants one SAT block"

mutate "mkfs: MXSADA is a whole block" cmd_mkfs.c \
	's|#define MK_MXSADA 118|#define MK_MXSADA 128|' \
	"a larger one wants two"

mutate "mkfs: a super cluster is not a cluster" cmd_mkfs.c \
	's|m.bsc = bpc;|m.bsc = bpc * 2;|' \
	"a super cluster is a cluster"

mutate "mkfs: the MFD does not list itself" cmd_mkfs.c \
	's|for (e = 0; e < MK_NUFD; e++) {|for (e = 1; e < MK_NUFD; e++) {|' \
	"the MFD lists the seven UFDs REFRESH creates, in its order"

mutate "mkfs: the SAT is not written" cmd_mkfs.c \
	's|if (m.used\[clu\])|if (0)|' \
	"and the checker accepts it"

mutate "mkfs: no volume label, so a foreign pack" cmd_mkfs.c \
	's|vol(&m.w\[T10_HOM_VSY\], "TOPS-10");|;|' \
	"HOMVSY says TOPS-10, in VOLPTT's byte order"

mutate "mkfs: volume label packed like SIXBIT" cmd_mkfs.c \
	's|{18, 26, 0, 8}|{30, 24, 18, 12}|' \
	"HOMVSY says TOPS-10, in VOLPTT's byte order"

mutate "mkfs: claims first place in the search list" cmd_mkfs.c \
	's|system ? 0 : T10_WORD_MASK|0|' \
	"HOMSRC says NOT in the SYS search list"

mutate "mkfs: HOMSIC left zero, the bad-home-blocks flag" cmd_mkfs.c \
	's|m.w\[T10_HOM_SIC\] = m.spu;|;|' \
	"HOMSIC is not zero, which is the bad-home-blocks flag"

mutate "check: HOMPT1 is not checked" cmd_check.c \
	's|check_pt1(&c);||' \
	"check catches a zero HOMPT1"

mutate "check: HOMPT1 compared whole, not by cluster" cmd_check.c \
	's@got = (c->pt1 >> c->cl_p) & ((UINT64_C(1) << c->cl_s) - 1);@got = c->pt1;@' \
	"but a stale count field is not a problem"

mutate "mkfs: the swapping area buries a SAT region start" cmd_mkfs.c \
	's|uint64_t k = m.spu / 2;|uint64_t k = 0;|' \
	"  and it is not at the very front, where it used to be"

mutate "mkfs: XPNPPN written in decimal, so [12,1]" cmd_mkfs.c \
	's|{010, 01, 0750,|{10, 01, 0750,|' \
	"the MFD lists the seven UFDs REFRESH creates, in its order"

mutate "mkfs: every skeleton UFD gets the same protection" cmd_mkfs.c \
	's|T10_RIP_ABC, mk_ufd\[k\].prot,|T10_RIP_ABC, mk_ufd[0].prot,|' \
	"  [3,3] carries protection 777"

# This used to shorten the MFD's RIBSIZ to two entries' worth, and that stopped
# biting when a directory's RIBSIZ became a whole block: 4 words and 14 words both
# round to 128, so the pre-rounded value is no longer observable at all.  The check
# is about the MFD's CONTENTS, so the mutant is now aimed there.
mutate "mkfs: the MFD lists only itself and SYS:" cmd_mkfs.c \
	's|for (e = 0; e < MK_NUFD; e++) {|for (e = 0; e < 2; e++) {|' \
	"the MFD lists the seven UFDs REFRESH creates, in its order"

mutate "mkfs: CRASH.EXE without the .EXE directory page" cmd_mkfs.c \
	's|uint64_t db = m.k4c \* (1024 / m.wpb) + 4;|uint64_t db = m.k4c * (1024 / m.wpb);|' \
	"-C 512 makes the reference pack's CRASH.EXE, to the word"

mutate "mkfs: CRASH.EXE copy at the end of the allocation" cmd_mkfs.c \
	's|if (wr(&m, m.crash + m.crashblk + 1) < 0)|if (wr(\&m, m.crash + n * m.bpc - 1) < 0)|' \
	"  and its redundant RIB sits right after the last data block"

mutate "mkfs: RIBUFD left zero, which breaks wildcard lookups" cmd_mkfs.c \
	's|m->w\[T10_RIB_UFD\] = ufdblk;|m->w[T10_RIB_UFD] = 0;|' \
	"every skeleton UFD names the MFD in RIBUFD"

mutate "write: RIBUNI ignored even when -S names a serial" write.c \
	's|w\[T10_RIB_UNI\] = r->uni;|w[T10_RIB_UNI] = 0;|' \
	"with -S 10001, RIBUNI is drive 0 and serial 4097"

mutate "write: RIBUNI drive mask left out" write.c \
	's%r.uni |= T10_UNI_DRV(r.ex\[k\].unit);%;%' \
	"with -S 10001, RIBUNI is drive 0 and serial 4097"

mutate "image: the in-use guard does not fire" image.c \
	's|if (writable \&\& getenv("T10FS_IGNORE_INUSE") == NULL) {|if (0) {|' \
	"writing to an image another process holds is refused"

mutate "check: BAT entry read as old-style always" cmd_check.c \
	's|if (!(e\[0\] \& T10_BAT_NTP))|if (1)|' \
	"a new-style bad region past the unit is caught, with its block count"

mutate "check: BAT region count not bounded" cmd_check.c \
	's|else if (2 \* pairs > avail |else if (0 \&\& 2 * pairs > avail |' \
	"and more regions than BAFFIR reserves room for is caught on its own"

mutate "check: HOMUN1 not compared with HOMMFD" cmd_check.c \
	's|\tcheck_un1(&c);|\t;|' \
	"check objects when HOMUN1 names the wrong unit"

mutate "mkfs: skeleton UFDs back to one cluster" cmd_mkfs.c \
	's|uint64_t n = i < 2 ? m.dirclu : m.minclu, k;|uint64_t n = i < 2 ? m.dirclu : 1, k;|' \
	"  and none of them had to grow to do it"

mutate "verify: numbers read with bare strtoull again" cmd_manifest.c \
	's|if (parse_u64_base(f\[1\], 10, \&e->words) < 0)|if (0)|' \
	"verify rejects '-1' as a malformed line"

mutate "mkfs: HOMPUF left zero" cmd_mkfs.c \
	's|m.w\[T10_HOM_PUF\] = m.ufdblk\[2\];|;|' \
	"and HOMPUF names the spooling UFD"

mutate "mkfs: HOMLOG left zero, so the unit is in no structure" cmd_mkfs.c \
	's|t10_sixbit_pack_folded(m.unitname, &m.w\[T10_HOM_LOG\]);||' \
	"HOMLOG names the unit within the structure"

mutate "mkfs: HOMGRP left zero, so an ENTER allocates nothing" cmd_mkfs.c \
	's|m.w\[T10_HOM_GRP\] = 30;|m.w[T10_HOM_GRP] = 0;|' \
	"HOMGRP is GRPDEF's 30 blocks, not zero"

mutate "mkfs: HOMPRV zeroed like HOMNXT" cmd_mkfs.c \
	's|t10_sixbit_pack_folded(m.unitname, &m.w\[T10_HOM_PRV\]);||' \
	"HOMPRV points at this unit, because the ring is one long"

mutate "mkfs: HOMPT1 is the MFD block, not the pointer" cmd_mkfs.c \
	's@((m.dirclu & 07777) << 24) | ((m.mfd / m.bpc) & 077777)@m.mfd@' \
	"HOMPT1 copies the MFD's first retrieval pointer"

mutate "mkfs: [1,4] is never created, so SAT.SYS is unreachable" cmd_mkfs.c \
	's|siz = 2 \* nsys; /\* \[1,4\] lists the skeleton files \*/|siz = 0;|' \
	"[1,4] lists the four files REFRESH creates"

mutate "mkfs: HOME.SYS does not cover the home area" cmd_mkfs.c \
	's@cnt\[nptr++\] = m.homeclu;@cnt[nptr++] = 1;@' \
	"and HOME.SYS is the file that owns block 0"

mutate "mkfs: RIBSIZ counts the redundant RIB too" cmd_mkfs.c \
	's@#define SKEL_SIZ(nclu_before) (((nclu_before) \* m.bpc - 1) \* m.wpb)@#define SKEL_SIZ(nclu_before) (((nclu_before) * m.bpc) * m.wpb)@' \
	"HOME.SYS is 3712 words in 40 blocks, as on a real pack"

mutate "mkfs: no BAT blocks" cmd_mkfs.c \
	's|m.w\[T10_BLK_COD\] = T10_CODBAT;|;|' \
	"and CODBAT"

mutate "check: SAT bits read from the wrong end" cmd_check.c \
	's%c->satbits\[cur\]\[cl\] = (blkw\[j\] >> (T10_WORD_BITS - 1 - b)) \& 1;%c->satbits[cur][cl] = (blkw[j] >> b) \& 1;%' \
	"check is clean on a good structure"

mutate "check: no ceiling on a claimed unit size" cmd_check.c \
	's|if (c->nblocks > CK_MAXBLOCKS) {|if (0) {|' \
	"a unit claiming more blocks than any disk is reported, not allocated for"

# THE TWO HOM-BLOCK BOUNDS THE FUZZER PAID FOR, one per implementation, because
# each has its own copy and neither may lose it.
mutate "structure: HOMSPU not bounded by the unit's blocks" structure.c \
	's|if (st->spu > st->nblocks) {|if (0) {|' \
	"and put refuses it by name rather than asking for the memory"

mutate "check: HOMSPU not bounded by the unit's blocks" cmd_check.c \
	's|if (c->spu > c->nblocks) {|if (0) {|' \
	"check names a HOM block claiming more SAT blocks than the unit has"

# A DIRECTORY'S RIBSIZ IS A WHOLE NUMBER OF BLOCKS -- the monitor's convention,
# measured on 48 UFDs and 273 SFDs across three packs.  Three ways to lose it: the
# writer going back to two words per entry, `mkfs` writing the entry count as it
# stands, and the exposed slots left unzeroed (which turns whatever was in a
# recycled cluster into entries).
mutate "dir: RIBSIZ back to two words per entry" write.c \
	's|w\[T10_RIB_SIZ\] = newsiz;|w[T10_RIB_SIZ] = rb.siz + 2;|' \
	"one file makes a directory one block long"

mutate "mkfs: skeleton RIBSIZ not rounded to a block" cmd_mkfs.c \
	's|siz = ((siz - 1) / m.wpb + 1) \* m.wpb;|siz = siz;|' \
	"and the MFD is one block, not the 14 words its entries occupy"

mutate "dir: only the slot is zeroed, not what RIBSIZ exposed" write.c \
	's|for (i = (unsigned)(rb.siz % wpb); i < wpb; i++)|for (i = (unsigned)(rb.siz % wpb); i < (unsigned)(rb.siz % wpb) + 2; i++)|' \
	"a recycled block's 126 leftover words are zeroed by the rounding"

# DIRECTORY GROWTH.  Four ways to get it wrong, one of which was got wrong: the
# `move` condition started life as an unconditional zeroing of the last block,
# which is right for a directory this writer laid out and destroys entries in one
# it did not.  That is the mutant named "the old copy is always zeroed".
mutate "grow: a full directory is refused again" write.c \
	's|if (dir_grow(st, dirrib, err, errsz) < 0)|if (-1 < 0)|' \
	"a directory with no slack is grown"

mutate "grow: the old copy is always zeroed" write.c \
	's|^	if (move) {$|	if (1) {|' \
	"and the words that were already there are untouched"

mutate "grow: RIBALC not moved for the new cluster" write.c \
	's|^	w\[T10_RIB_ALC\] += st->bpc;$|	(void)0;|' \
	"and a grown UFD checks clean"

mutate "grow: the new cluster is never marked in use" write.c \
	's|^	sat_set(&sa, start, 1);$|	(void)0;|' \
	"and a grown UFD checks clean"

echo
echo "killed $killed, survived $survived"
[ "$survived" -eq 0 ]
