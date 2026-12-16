#!/bin/sh
# t10fs regression tests -- self-contained (every fixture is built here) and
# dependency-free (sh + coreutils).  Run:  make test
#
# Nothing in this suite reads the reference structure.  The reference image is
# not in the repo and never will be, so a suite that needed it would be a suite
# that only its author can run.  The proof against the real thing is a separate
# target, `make oracle`, and it is documented in docs/validation.md.
#
# What is exercised here is the word layer and the tools over it: the packings
# round-trip, the character encodings refuse what they cannot represent, and
# every path that takes a number off a disk or a command line is asked to
# handle one that is out of range.

set -u
T10=${T10:-./bin/t10fs}
[ -x "$T10" ] || T10=../bin/t10fs
[ -x "$T10" ] || { echo "run.sh: cannot find bin/t10fs (build first)"; exit 2; }
T10=$(cd "$(dirname "$T10")" && pwd)/$(basename "$T10")

T=$(mktemp -d) || exit 2
trap 'rm -rf "$T"' EXIT
pass=0; fail=0
#
# A CHECK'S FAILURE MESSAGE MUST BEGIN WITH ITS SUCCESS MESSAGE.
#
# `chk` gets this right for free -- it passes "$1" to both and appends the
# detail -- and a hand-written if/else has to do it on purpose.  It is not
# cosmetic: tests/mutants.sh names the check each mutation must break and finds
# it by searching the output for "FAIL <that name>", literally.  A `no` that
# reads "these could not receive a file" when the `ok` reads "every skeleton UFD
# can receive a file" is a check the harness can never see fail, so the mutant
# is reported SURVIVED and the check is unkillable -- decoration, and worse than
# decoration, because it looks like coverage.
#
# Two checks were written that way and shipped that way for exactly one
# mutation run.  Put the detail AFTER the name, never instead of it.
#
ok() { pass=$((pass + 1)); printf '  ok   %s\n' "$1"; }
no() { fail=$((fail + 1)); printf '  FAIL %s\n' "$1"; }
chk() { if [ "$2" = "$3" ]; then ok "$1"; else no "$1 (got '$2', want '$3')"; fi; }

# A zeroed image of N 1024-byte blocks.  1024 = 128 words x 8 bytes, the le64
# block; the tests that use another packing size their own.
mkimg() { dd if=/dev/zero of="$1" bs=1024 count="$2" 2>/dev/null; }

# Run a command under a time limit; 124 if it had to be killed.  macOS has no
# timeout(1), and a bare `timeout ...` there exits 127 -- which is neither 124
# nor a crash, so every hang check would silently pass instead of running.
if command -v timeout >/dev/null 2>&1; then
	tmo() { _s=$1; shift; timeout "$_s" "$@"; }
elif command -v gtimeout >/dev/null 2>&1; then
	tmo() { _s=$1; shift; gtimeout "$_s" "$@"; }
else
	tmo() {
		_s=$1; shift
		"$@" & _p=$!
		_i=0
		while kill -0 "$_p" 2>/dev/null; do
			[ "$_i" -ge "$_s" ] && {
				kill -9 "$_p" 2>/dev/null
				wait "$_p" 2>/dev/null
				return 124
			}
			_i=$((_i + 1))
			sleep 1
		done
		wait "$_p"
	}
fi

# Did it exit with a plain error rather than dying?  A signal (>128) or a
# sanitizer abort is a failure even though both are "non-zero".
died() { [ "$1" -gt 128 ] || [ "$1" -eq 124 ]; }

echo "t10fs regression tests ($T10)"

# ---------------------------------------------------------------- encodings

# 1. SIXBIT, both directions, against a word measured off a real structure.
got=$("$T10" sixbit -e HOM 2>/dev/null | awk '{print $1}')
chk "sixbit encode HOM" "$got" "505755000000"
got=$("$T10" sixbit -d 505755000000 2>/dev/null | sed 's/.*|\(.*\)|/\1/')
chk "sixbit decode 0505755000000" "$got" "HOM   "
got=$("$T10" sixbit -e DSKB0 2>/dev/null | awk '{print $1}')
chk "sixbit encode DSKB0" "$got" "446353422000"

# 2. Refuse, never truncate.  Seven characters do not fit in a SIXBIT word, and
#    the failure that matters is not "it errored" but "it did not quietly
#    produce the six-character word", which would collide with a real name.
out=$("$T10" sixbit -e ABCDEFG 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*cannot be represented*}" ]; then
	ok "sixbit refuses a 7-character name"
else
	no "sixbit refuses a 7-character name (rc=$rc out=$out)"
fi

# 3. SIXBIT has no lowercase.  Refuse it; fold only when asked in so many words.
"$T10" sixbit -e abc >/dev/null 2>&1 && no "sixbit refuses lowercase" || ok "sixbit refuses lowercase"
a=$("$T10" sixbit -f -e abc 2>/dev/null | awk '{print $1}')
b=$("$T10" sixbit -e ABC 2>/dev/null | awk '{print $1}')
chk "sixbit -f folds case" "$a" "$b"

# 4. 7-bit ASCII: five characters per word, and bit 35 is not part of the text.
got=$("$T10" sixbit -a -e HELLO 2>/dev/null | awk '{print $1}')
back=$("$T10" sixbit -a -d "$got" 2>/dev/null | sed 's/.*|\(.*\)|/\1/')
chk "ascii7 round-trip" "$back" "HELLO"
"$T10" sixbit -a -e SIXCHR >/dev/null 2>&1 && no "ascii7 refuses 6 characters" || ok "ascii7 refuses 6 characters"

# 5. Value syntax: octal is the default, and the other forms agree with it.
oct=$("$T10" sixbit -d 777777000000 2>/dev/null | awk '{print $1}')
hlf=$("$T10" sixbit -d 777777,,000000 2>/dev/null | awk '{print $1}')
hex=$("$T10" sixbit -d 0xFFFFC0000 2>/dev/null | awk '{print $1}')
chk "lh,,rh parses as the same word" "$hlf" "$oct"
chk "hex parses as the same word" "$hex" "$oct"

# 6. A value wider than 36 bits is an error, not a masked-off surprise.
"$T10" sixbit -d 1000000000000 >/dev/null 2>&1 && no "36-bit range enforced" || ok "36-bit range enforced"

# ------------------------------------------------------------------- images

# 7. info describes a file it has never seen the inside of.
mkimg "$T/a.dsk" 8
got=$("$T10" info "$T/a.dsk" 2>/dev/null | awk '/^blocks/{print $2}')
chk "info block count" "$got" "8"
got=$("$T10" info "$T/a.dsk" 2>/dev/null | awk '/^words/{print $2}')
chk "info word count" "$got" "1024"

# 8. poke writes words; dump reads them back.  This is also the fixture
#    mechanism every test below depends on, so it is asserted first.
"$T10" poke "$T/a.dsk" 1:0 sixbit:HOM 446353422000 >/dev/null 2>&1
got=$("$T10" dump -w 0 -n 2 "$T/a.dsk" 1 2>/dev/null | awk '$1=="0"{print $2}')
chk "poke sixbit: then dump" "$got" "505755000000"
# The SIXBIT column is space-padded, which is the format's own convention --
# match the whole field including the padding rather than a word-split token.
if "$T10" dump "$T/a.dsk" 1 2>/dev/null | grep -q '|DSKB0 |'; then
	ok "dump shows space-padded SIXBIT"
else
	no "dump shows space-padded SIXBIT"
fi

# 9. -n changes nothing.  A dry run that writes is worse than no dry run.
cp "$T/a.dsk" "$T/n.dsk"
"$T10" poke -n "$T/n.dsk" 2:0 777777777777 >/dev/null 2>&1
if cmp -s "$T/a.dsk" "$T/n.dsk"; then ok "poke -n writes nothing"; else no "poke -n writes nothing"; fi

# 10. A run that would fall off the end changes NOTHING -- not the words that
#     would have fit.  Half a write is the failure mode that leaves an image
#     looking plausible.
cp "$T/a.dsk" "$T/e.dsk"
"$T10" poke "$T/e.dsk" 7:126 1 2 3 4 >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && cmp -s "$T/a.dsk" "$T/e.dsk"; then
	ok "poke past the end is all-or-nothing"
else
	no "poke past the end is all-or-nothing (rc=$rc)"
fi

# 11. Out-of-range block and word: an error, not a read of whatever was next in
#     memory.  Under `make test-san` this is the check that has teeth.
tmo 10 "$T10" dump "$T/a.dsk" 8 >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "dump past the last block errors"; else no "dump past the last block errors (rc=$rc)"; fi
tmo 10 "$T10" dump -w 128 "$T/a.dsk" 0 >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "dump past the last word errors"; else no "dump past the last word errors (rc=$rc)"; fi
tmo 10 "$T10" poke "$T/a.dsk" 99:0 1 >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "poke past the last block errors"; else no "poke past the last block errors (rc=$rc)"; fi

# 11b. A word window that runs off the end of the block is clamped to the block,
#      not walked off it.  Counting the lines is the point: the number proves
#      where the loop stopped, and under `make test-san` reading past the
#      block's words is an abort rather than a plausible extra line.
n=$(tmo 10 "$T10" dump -z -w 120 -n 20 "$T/a.dsk" 0 2>/dev/null | grep -c ',,')
chk "dump -w/-n is clamped to the block" "$n" "8"

# 12. A reversed range prints nothing today; it must say so rather than
#     succeed silently, which reads as "there was nothing there".
"$T10" dump "$T/a.dsk" 5-2 >/dev/null 2>&1 && no "reversed block range refused" || ok "reversed block range refused"

# 13. An image whose size is not a whole number of blocks: describable, and the
#     whole blocks in it are still readable.
mkimg "$T/odd.dsk" 3
dd if=/dev/zero bs=1 count=17 >> "$T/odd.dsk" 2>/dev/null
got=$("$T10" info "$T/odd.dsk" 2>/dev/null | awk '/^blocks/{print $2}')
chk "odd-tailed image: whole blocks" "$got" "3"
got=$("$T10" info "$T/odd.dsk" 2>/dev/null | awk '/^odd tail/{print $3}')
chk "odd-tailed image: tail reported" "$got" "17"
tmo 10 "$T10" dump "$T/odd.dsk" 2 >/dev/null 2>&1; rc=$?
if [ $rc -eq 0 ]; then ok "odd-tailed image: last whole block reads"; else no "odd-tailed image: last whole block reads"; fi

# ------------------------------------------------------------------ packing

# 14. The acceptance test for the bottom layer, in miniature: decode every word
#     and re-encode it, and require byte identity.  `make oracle` runs the same
#     thing over 39,398,400 words of a real structure.
i=0
while [ $i -lt 8 ]; do
	"$T10" poke "$T/a.dsk" "$i:$((i * 7))" 777777777777 123456654321 000000000001 sixbit:ZZZZZZ >/dev/null 2>&1
	i=$((i + 1))
done
"$T10" repack "$T/a.dsk" "$T/rt.dsk" >/dev/null 2>&1
if cmp -s "$T/a.dsk" "$T/rt.dsk"; then ok "repack le64->le64 byte-identical"; else no "repack le64->le64 byte-identical"; fi

# 15. Cross-packing round trip: through a packing with a different stride and
#     back.  The sizes must differ, or the conversion did not happen.
"$T10" repack -P core "$T/a.dsk" "$T/c.core" >/dev/null 2>&1
"$T10" repack -p core "$T/c.core" "$T/back.dsk" >/dev/null 2>&1
csz=$(wc -c < "$T/c.core"); asz=$(wc -c < "$T/a.dsk")
chk "core image is 5/8 the size" "$csz" "$((asz / 8 * 5))"
if cmp -s "$T/a.dsk" "$T/back.dsk"; then ok "repack le64->core->le64 byte-identical"; else no "repack le64->core->le64 byte-identical"; fi

# 15b. A word is 36 bits, and the other 28 in an le64 container are not part of
#      it.  An image whose containers are full of ones must read as 36-bit words
#      and be written back with those 28 bits clear -- so a repack NORMALISES it
#      rather than preserving it.  This is the "never lay a host integer over
#      image bytes" invariant, stated as an observable.
#
#      It is also what makes `make oracle` mean something: byte identity over a
#      real 300 MB structure is only achievable because nothing up there is set,
#      which the round trip proves rather than assumes.
head -c 1024 /dev/zero 2>/dev/null | tr '\000' '\377' > "$T/ones.dsk"
got=$("$T10" dump "$T/ones.dsk" 0 2>/dev/null | awk '$1=="0"{print $2}')
chk "a full container reads as 36 bits" "$got" "777777777777"
"$T10" repack "$T/ones.dsk" "$T/ones.rt" >/dev/null 2>&1
if cmp -s "$T/ones.dsk" "$T/ones.rt"; then
	no "repack clears the 28 bits outside the word"
else
	ok "repack clears the 28 bits outside the word"
fi
got=$("$T10" dump "$T/ones.rt" 0 2>/dev/null | awk '$1=="0"{print $2}')
chk "and the word itself survives" "$got" "777777777777"

# 16. be64 is the same container the other way round, so the round trip holds
#     and the bytes on the way through must NOT match the le64 image.
"$T10" repack -P be64 "$T/a.dsk" "$T/b.be" >/dev/null 2>&1
"$T10" repack -p be64 "$T/b.be" "$T/b.back" >/dev/null 2>&1
if cmp -s "$T/a.dsk" "$T/b.back" && ! cmp -s "$T/a.dsk" "$T/b.be"; then
	ok "repack le64<->be64 round-trips and differs on the way"
else
	no "repack le64<->be64 round-trips and differs on the way"
fi

# 16b. dbd9 is the first packing with TWO words per group, sharing a byte
#      between them, so it is the one that actually exercises the group-based
#      interface rather than merely fitting it.  Nine bytes per two words means
#      a dbd9 image is 9/16 the size of the same words in le64.
"$T10" repack -P dbd9 "$T/a.dsk" "$T/d9.dsk" >/dev/null 2>&1
"$T10" repack -p dbd9 "$T/d9.dsk" "$T/d9.back" >/dev/null 2>&1
chk "dbd9 image is 9/16 the size" "$(wc -c < "$T/d9.dsk" | tr -d ' ')" "$(( $(wc -c < "$T/a.dsk") / 16 * 9 ))"
if cmp -s "$T/a.dsk" "$T/d9.back"; then ok "repack le64->dbd9->le64 byte-identical"; else no "repack le64->dbd9->le64 byte-identical"; fi

# 16c. An ODD number of words leaves a half-used final group.  This does NOT
#      round-trip byte-for-byte and should not: nine bytes hold two words, so
#      three words occupy two groups and the fourth word comes back as a zero
#      the input never had.  That is padding, not corruption -- but the words
#      that WERE there must survive exactly, and the invented one must be zero.
head -c 24 /dev/zero > "$T/three.dsk"        # three le64 words
"$T10" poke "$T/three.dsk" -B 3 0:0 777777777777 123456654321 000000000007 >/dev/null 2>&1
"$T10" repack -P dbd9 "$T/three.dsk" "$T/three.d9" >/dev/null 2>&1
chk "dbd9 rounds 3 words up to 2 groups" "$(wc -c < "$T/three.d9" | tr -d ' ')" "18"
"$T10" repack -p dbd9 "$T/three.d9" "$T/three.back" >/dev/null 2>&1
chk "and back as 4 words" "$(wc -c < "$T/three.back" | tr -d ' ')" "32"
if head -c 24 "$T/three.back" | cmp -s - "$T/three.dsk"; then
	ok "dbd9 partial group preserves the real words"
else
	no "dbd9 partial group preserves the real words"
fi
chk "and pads with a zero word" "$(tail -c 8 "$T/three.back" | od -An -tx1 | tr -d ' \n')" "0000000000000000"

# 17. Reading an le64 image as core is not an error -- the bytes are just words
#     in another packing -- but it must not be mistaken for the same data.
"$T10" repack -p core -P core "$T/a.dsk" "$T/mis.dsk" >/dev/null 2>&1
if ! cmp -s "$T/a.dsk" "$T/mis.dsk"; then ok "wrong -p yields different words"; else no "wrong -p yields different words"; fi

# 18. Destroying the input while reporting success is the worst failure a tool
#     of this kind has.  Refuse the aliasing case outright.
#
#     -f is not decoration here.  Without it the "will not clobber" guard in
#     test 19 refuses first and this check passes without ever reaching the
#     aliasing guard -- which is exactly what tests/mutants.sh caught: disabling
#     same_file() left the suite green.
cp "$T/a.dsk" "$T/self.dsk"
"$T10" repack -f "$T/self.dsk" "$T/self.dsk" >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && cmp -s "$T/a.dsk" "$T/self.dsk"; then
	ok "repack refuses infile == outfile"
else
	no "repack refuses infile == outfile (rc=$rc)"
fi

# 19. And do not clobber an existing file without being told to.
echo keepme > "$T/exists"
"$T10" repack "$T/a.dsk" "$T/exists" >/dev/null 2>&1
chk "repack will not clobber" "$(cat "$T/exists")" "keepme"
"$T10" repack -f "$T/a.dsk" "$T/exists" >/dev/null 2>&1
if cmp -s "$T/a.dsk" "$T/exists"; then ok "repack -f clobbers"; else no "repack -f clobbers"; fi

# 20. A file that is not a whole number of words in the stated packing cannot be
#     repacked without inventing or dropping bits.  Say so.
printf 'abc' > "$T/short"
out=$("$T10" repack "$T/short" "$T/short.out" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*whole number*}" ]; then
	ok "repack refuses a partial trailing word"
else
	no "repack refuses a partial trailing word (rc=$rc)"
fi
"$T10" repack "$T/empty.in" "$T/empty.out" >/dev/null 2>&1 && no "repack refuses a missing input" || ok "repack refuses a missing input"

# 21. An unknown packing names the ones it knows instead of falling back to a
#     default and reading the image wrong.
out=$("$T10" info -p vax "$T/a.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*le64*}" ]; then ok "unknown packing lists the known ones"; else no "unknown packing lists the known ones"; fi

# 22. The packings table carries provenance, and le64 is the measured one.
out=$("$T10" packings 2>/dev/null)
if [ -z "${out##*le64*confirmed*}" ]; then ok "packings marks le64 confirmed"; else no "packings marks le64 confirmed"; fi
if [ -z "${out##*core*corroborated*}" ]; then ok "packings marks core corroborated"; else no "packings marks core corroborated"; fi
# "data8" is the same packing under pdp10-its-disassembler's name for it.
a=$("$T10" repack -P data8 "$T/a.dsk" "$T/d8.dsk" >/dev/null 2>&1; echo $?)
if [ "$a" = 0 ] && cmp -s "$T/a.dsk" "$T/d8.dsk"; then ok "data8 is an alias for le64"; else no "data8 is an alias for le64"; fi

# ---------------------------------------------------------------- dispatch

# 23. Non-block-sized packings work end to end, which is the point of the layer
#     being pluggable: a core-packed image has 5-byte words, so its blocks are
#     640 bytes and nothing above cares.
dd if=/dev/zero of="$T/p.core" bs=640 count=4 2>/dev/null
"$T10" poke -p core "$T/p.core" 2:3 sixbit:TOPS10 >/dev/null 2>&1
got=$("$T10" dump -p core "$T/p.core" 2 2>/dev/null | awk '$1=="3"{print $4}')
chk "poke/dump through a 5-byte packing" "$got" "|TOPS10|"

# 24. Dispatch: help succeeds, an unknown command does not, and neither dies.
tmo 10 "$T10" help >/dev/null 2>&1; chk "help exits 0" "$?" "0"
tmo 10 "$T10" frobnicate >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "unknown command errors"; else no "unknown command errors (rc=$rc)"; fi
tmo 10 "$T10" >/dev/null 2>&1; rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "no command errors"; else no "no command errors (rc=$rc)"; fi

# 25. Every subcommand run with no arguments prints its usage and exits without
#     dying.  This is cheap and it catches the argv[optind] read that happens
#     one option-parsing edit later.
for c in info dump packings repack sixbit poke; do
	tmo 10 "$T10" "$c" >/dev/null 2>&1; rc=$?
	if died $rc; then no "$c with no arguments does not die (rc=$rc)"; fi
done
ok "every subcommand survives being run with no arguments"

# --------------------------------------------------------------- structure

# A whole TOPS-10 structure, built here with `poke` from the field offsets in
# t10fs.h.  This is the suite's most important fixture and its most demanding
# one: nothing is copied out of a real image, so if the reader and this builder
# disagree with the monitor source, they have to disagree in the SAME direction
# to pass -- and `make oracle` reads a real structure, which they cannot both
# fool.  Word indices are DECIMAL here; the source (and t10fs.h) writes them in
# octal, so each is commented with the symbol it is.
#
# 64 blocks, one block per cluster, one SAT block.  Layout:
#   1  HOM      20 SAT.SYS RIB   21 SAT bits    30 MFD RIB    31 MFD data
#   40 [1,4] RIB   41 UFD data   44 [1,10] RIB  50 file RIB   51 file data
#
# Blocks per SUPER cluster is 2 while blocks per cluster is 1, deliberately.  On
# every real structure seen so far they are both 10, so a reader that confused
# the two would be right by accident everywhere and this fixture is the only
# place the difference can be observed.
# A BAT block, one past a HOM block, as REFRESH writes it: SIXBIT `BAT`, then
# BAFFIR = -(BLKCOD - BAFREG),,BAFREG -- a negative count of the words available
# for bad-region pairs and where they start -- and CODBAT in the code word.  The
# counts stay zero: no drive here has ever had a bad region.  Verified against a
# real pack, which carries exactly 777606,,000004.
mkbat() {
	"$T10" poke "$1" "$2":0 424164000000 >/dev/null 2>&1
	"$T10" poke "$1" "$2":1 777606000004 >/dev/null 2>&1
	"$T10" poke "$1" "$2":126 000000606060 >/dev/null 2>&1
}

mkstr() {
	img=$1
	mkimg "$img" 64
	# --- HOM block, and the redundant copy it names -------------------
	mkhom "$img" 1 1
	mkhom "$img" 10 12
	mkbat "$img" 2
	mkbat "$img" 11
	# --- SAT.SYS: RIB at 20, one SAT block at 21 ---------------------
	mkrib "$img" 20 1,,4 sixbit:SAT 634163,,0 2 2 0 400000 100000024 100000025
	#             blk ppn  name      ext=SYS  siz alc sts  ptrs: RIB, SAT block
	# 64 clusters in two words.  The free ones are clusters 22-29 and 32-33,
	# which no file here uses -- so `t10fs check` can hold the SAT against
	# what the files actually claim.  The pattern is deliberately not uniform:
	# with an all-ones or all-zeros word the bit ORDER inside it cannot be
	# observed, and reading from the wrong end frees clusters that ARE in use,
	# which is what the checker then reports.
	# The second word's LAST eight bits are clear, and they cover clusters
	# 64-71, which do not exist -- so they are never counted.  Read from the
	# wrong end they land on clusters 36-43, which ARE in use, and both the
	# free count and `check` say so.  A word of all ones cannot show that:
	# reversing a uniform word changes nothing, and reversing any word leaves
	# the NUMBER of free bits the same.  Only the truncation makes order
	# observable.
	"$T10" poke "$img" 21:0 777777740063 777777777400 >/dev/null 2>&1
	# --- MFD: RIB at 30, data at 31, one entry for [1,4] -------------
	mkrib "$img" 30 1,,1 1,,1 654644,,0 200 2 400000 400000 100000036 100000037
	# The MFD lists ITSELF, as a real one does: [1,1] names the MFD's own RIB.
	# Without this the checker's directory cycle guard is never exercised.
	"$T10" poke "$img" 31:0 1,,1 654644,,17 >/dev/null 2>&1   # CUP 15 -> block 30
	"$T10" poke "$img" 31:2 1,,4 654644,,24 >/dev/null 2>&1   # CUP 20 -> block 40
	# A second, empty UFD at PPN [1,10] -- OCTAL 10, which is 8.  It exists so
	# that reading a PPN as decimal is observable: decimal [1,10] is a
	# different directory, and there is no such directory here.
	"$T10" poke "$img" 31:4 1,,10 654644,,26 >/dev/null 2>&1  # CUP 22 -> block 44
	# Two blocks: the RIB and one data block.  A real empty UFD is written
	# with slack -- an empty one on the reference pack has RIBSIZ 0 and ten
	# blocks -- and a fixture whose empty directory owns nothing but its own
	# RIB cannot receive a file, which no real one has that problem.
	mkrib "$img" 44 1,,1 1,,10 654644,,0 0 2 400000 400000 100000054 100000055
	# --- [1,4]: RIB at 40, data at 41, one entry for HELLO.TXT -------
	mkrib "$img" 40 1,,1 1,,4 654644,,0 200 2 400000 400000 100000050 100000051
	"$T10" poke "$img" 41:0 sixbit:HELLO 647064,,31 >/dev/null 2>&1  # CUP 25 -> block 50
	# --- sub-file directories, nested two deep ---------------------
	# An SFD is an ordinary directory file whose entry carries the SFD
	# extension and whose RIB has RIPDIR.  A CUP addresses super-clusters, so
	# every RIB has to sit on an EVEN block here (bsc=2).
	mkrib "$img" 42 1,,4 sixbit:SUB 634644,,0 200 2 400000 400000 100000052 100000053
	"$T10" poke "$img" 43:0 sixbit:INNER 647064,,27 sixbit:DEEP 634644,,30 >/dev/null 2>&1
	mkrib "$img" 46 1,,4 sixbit:INNER 647064,,0 2 2 0 400000 100000056 100000057
	"$T10" poke "$img" 47:0 ascii:INNER ascii:FILE! >/dev/null 2>&1
	mkrib "$img" 48 1,,4 sixbit:DEEP 634644,,0 200 2 400000 400000 100000060 100000061
	"$T10" poke "$img" 49:0 sixbit:DEEPF 647064,,36 >/dev/null 2>&1
	mkrib "$img" 60 1,,4 sixbit:DEEPF 647064,,0 2 2 0 400000 100000074 100000075
	"$T10" poke "$img" 61:0 ascii:DEEPF ascii:ILE!! >/dev/null 2>&1
	# ...and a file that merely CALLS itself .SFD without being a directory
	mkrib "$img" 62 1,,4 sixbit:NOTDIR 634644,,0 2 2 0 400000 100000076 100000077
	"$T10" poke "$img" 63:0 ascii:NOTAD ascii:IRECT >/dev/null 2>&1
	# A PLAIN FILE with the same name as the SFD, and listed BEFORE it, so
	# that finding a sub-file directory by name alone picks the wrong one.
	# Two entries may share a name; only name AND extension identify a file.
	mkrib "$img" 58 1,,4 sixbit:SUB 647064,,0 2 2 0 400000 100000072 100000073
	"$T10" poke "$img" 59:0 ascii:PLAIN ascii:FILE! >/dev/null 2>&1
	"$T10" poke "$img" 41:6 sixbit:SUB 647064,,35 sixbit:SUB 634644,,25 >/dev/null 2>&1
	"$T10" poke "$img" 41:10 sixbit:NOTDIR 634644,,37 >/dev/null 2>&1
	# --- HELLO.TXT: RIB at 50, data at 51, two words of text ---------
	# The last pointer carries checksum 4, which puts a 1 in bit 0400000 --
	# the RIPNUB bit.  A real pointer did exactly this, and a reader that
	# tests RIPNUB to spot unit-change pointers skips the file's only data.
	# HELLO.TXT covers three clusters: its RIB at 50, a REDUNDANT COPY of that
	# RIB at 52, and its data at 51 and 53.  TOPS-10 writes a redundant copy
	# of every RIB and both come out of the file's own allocation -- that is
	# what RIBALC's "INCLUDING BOTH RIBS" counts -- and on a fragmented file
	# the copy lands in the middle of the data, as it did on the real one this
	# was found on.  A reader that skips only the primary reads the copy as
	# data and every byte after it is wrong.
	mkrib "$img" 50 1,,4 sixbit:HELLO 647064,,0 202 4 0 400000 100000062 100000063 100000064 157700065
	"$T10" poke "$img" 51:0 ascii:HELLO ascii:WORLD >/dev/null 2>&1
	mkrib "$img" 52 1,,4 sixbit:HELLO 647064,,0 202 4 0 400000 100000062 100000063 100000064 100000065
	# 577 is the REAL checksum of this block's first data word, not a value
	# chosen to look plausible: `t10fs cksum` on ascii:AGAIN gives it, and
	# `check` now verifies every pointer, so an invented one is a failure.
	# It still sets the bit RIPNUB occupies -- which is the whole point of
	# this pointer -- because 577 has bit 2 set.  An earlier fixture used a
	# bare 4 here, which set the same bit and was not a checksum of anything.
	"$T10" poke "$img" 53:0 ascii:AGAIN ascii:HERE! >/dev/null 2>&1
	# ...and a word of DATA that happens to hold CODRIB, which is why a RIB
	# has to be recognised by its name and PPN too: on the real multi-RIB
	# file, seven data blocks carried 777777 at word 126.
	"$T10" poke "$img" 53:126 777777 >/dev/null 2>&1
}

# mkhom <img> <block> <self>   -- <self> is written OCTAL, as poke reads it.
# The redundant HOM block must be identical to the primary except for the word
# that says which block it is; `t10fs check` compares them word by word.
mkhom() {
	_i=$1; _b=$2; _s=$3
	"$T10" poke "$_i" "$_b:0" sixbit:HOM sixbit:DSKT0 0 0 sixbit:TEST >/dev/null 2>&1
	"$T10" poke "$_i" "$_b:10" 1,,12 >/dev/null 2>&1      # HOMHOM  1 and 10
	"$T10" poke "$_i" "$_b:12" 2 40 >/dev/null 2>&1       # HOMBSC=2 HOMSCU=32
	"$T10" poke "$_i" "$_b:14" 301400,,3 171100,,3 1700,,3 1 >/dev/null 2>&1
	"$T10" poke "$_i" "$_b:25" 1 >/dev/null 2>&1          # HOMSPU  one SAT block
	"$T10" poke "$_i" "$_b:28" 24 >/dev/null 2>&1         # HOMSAT  block 20
	"$T10" poke "$_i" "$_b:38" 36 >/dev/null 2>&1         # HOMMFD  block 30
	# HOMPT1: a copy of the MFD's first retrieval pointer, one cluster at
	# cluster 30 (bpc is 1 here, so the cluster IS the block).  The monitor
	# reaches every directory through this word and nothing else; a fixture
	# that leaves it zero is one no TOPS-10 could open a file on.
	"$T10" poke "$_i" "$_b:39" 100000036 >/dev/null 2>&1  # HOMPT1  cnt 1, cluster 30
	"$T10" poke "$_i" "$_b:126" 707070 "$_s" >/dev/null 2>&1
}

# mkrib <img> <block> <ppn> <nam> <ext> <siz> <alc> <sts> <ptr>...
#
# The FIRST <ptr> is the unit-change pointer: RIPNUB (400000) or'd with the
# logical unit its pointers refer to.  The caller writes it rather than mkrib
# assuming 400000, because a file on unit 1 really does begin 400001 -- checked
# against a real two-unit pack, where a unit-0 file starts 400000 and a unit-1
# file starts 400001.
mkrib() {
	_i=$1; _b=$2; _ppn=$3; _nam=$4; _ext=$5; _siz=$6; _alc=$7; _sts=$8
	shift 8
	"$T10" poke "$_i" "$_b:0" 777653,,41 >/dev/null 2>&1  # RIBFIR: -85,,33
	"$T10" poke "$_i" "$_b:1" "$_ppn" "$_nam" "$_ext" >/dev/null 2>&1
	"$T10" poke "$_i" "$_b:5" "$_siz" >/dev/null 2>&1     # RIBSIZ
	"$T10" poke "$_i" "$_b:9" "$_alc" >/dev/null 2>&1     # RIBALC
	"$T10" poke "$_i" "$_b:15" "$_sts" >/dev/null 2>&1    # RIBSTS
	"$T10" poke "$_i" "$_b:33" "$@" >/dev/null 2>&1        # unit-change, then ptrs
	# d: because poke reads a value as OCTAL by default and these block
	# numbers are decimal.  Without it every RIBSLF held the octal reading of
	# a decimal number -- harmless, since nothing validates RIBSLF -- until a
	# RIB at block 58 made the poke fail outright and took RIBCOD with it.
	"$T10" poke "$_i" "$_b:126" 777777 "d:$_b" >/dev/null 2>&1 # RIBCOD, RIBSLF
}

# A SECOND unit of the same structure, and unit 0 taught about it.  Geometry is
# 2 blocks per super cluster and 32 super clusters, so a CUP for unit 1 block 40
# is 1*32 + 40/2 = 52 -- a number that is neither the block nor the unit, which
# is the point: the three address encodings are distinguishable here.
mkstr2() {
	u0=$1; u1=$2
	mkstr "$u0"
	mkimg "$u1" 64
	# unit 1's own HOM block, and the redundant copy it names.  The copy used
	# to be missing, which nothing noticed until `check` was pointed at this
	# fixture: a unit whose HOM block names a copy that is not there is one
	# the monitor would treat as damaged.
	# `1 1` and `10 12`: the block address is decimal and BLKSLF is octal, so
	# the redundant block is number 10 and calls itself 12.
	for bs in "1 1" "10 12"; do
	  set -- $bs; b=$1; s=$2
	  "$T10" poke "$u1" "$b:0" sixbit:HOM sixbit:DSKT1 0 0 sixbit:TEST >/dev/null 2>&1
	  "$T10" poke "$u1" "$b:8" 1 >/dev/null 2>&1            # HOMLUN = 1
	  "$T10" poke "$u1" "$b:10" 1,,12 >/dev/null 2>&1
	  "$T10" poke "$u1" "$b:12" 2 40 >/dev/null 2>&1
	  "$T10" poke "$u1" "$b:14" 301400,,3 171100,,3 1700,,3 1 >/dev/null 2>&1
	  "$T10" poke "$u1" "$b:25" 1 >/dev/null 2>&1
	  "$T10" poke "$u1" "$b:126" 707070 "$s" >/dev/null 2>&1
	  mkbat "$u1" "$(( b + 1 ))"
	done
	# unit 1's SAT block.  Word 0 is all in use; word 1 marks the clusters
	# unit 1's own files occupy -- the [2,2] UFD at 40/41, UNIT1.TXT at
	# 50/51, CROSS.TXT's data at 55, and BIG.TXT's second RIB and data at
	# 58/59 -- and leaves the rest free.  It used to say the whole word was
	# free while those files sat in it, which nothing noticed until `check`
	# was pointed at this fixture and a WRITE landed on BIG.TXT's second RIB.
	"$T10" poke "$u1" 21:0 777777777777 030014230000 >/dev/null 2>&1
	# a UFD [2,2] on unit 1, holding one file that is also on unit 1
	mkrib "$u1" 40 1,,1 2,,2 654644,,0 200 2 400000 400001 100000050 100000051
	"$T10" poke "$u1" 41:0 sixbit:UNIT1 647064,,71 >/dev/null 2>&1  # CUP 57 -> unit 1 blk 50
	mkrib "$u1" 50 2,,2 sixbit:UNIT1 647064,,0 2 2 0 400001 100000062 100000063
	"$T10" poke "$u1" 51:0 ascii:SECON ascii:DUNIT >/dev/null 2>&1
	# A file whose RIB is on unit 0 but whose DATA is on unit 1: its pointer
	# list begins 400001, so only a reader that honours the unit-change
	# pointer finds it.  With the RIB and the data on the same unit, ignoring
	# that pointer still works by accident.
	mkrib "$u0" 54 1,,4 sixbit:CROSS 647064,,0 2 1 0 400001 100000067
	"$T10" poke "$u1" 55:0 ascii:CROSS ascii:UNITS >/dev/null 2>&1
	"$T10" poke "$u0" 41:2 sixbit:CROSS 647064,,33 >/dev/null 2>&1  # CUP 27 -> unit 0 blk 54
	# A file with TWO RIBs, the second on unit 1, reached by RIBXRA.  That
	# word is NOT a block number: it packs a 4-bit logical unit at value bit
	# 23 and a 23-bit CLUSTER address below it, the same layout as the
	# monitor's DEVRIB.  Unit 1, cluster 58 = (1<<23)|58 = 40000072 octal.
	mkrib "$u0" 56 1,,4 sixbit:BIG 647064,,0 400 2 0 400000 100000071
	"$T10" poke "$u0" 56:28 40000072 >/dev/null 2>&1                # RIBXRA
	"$T10" poke "$u0" 57:0 ascii:FIRST >/dev/null 2>&1
	mkrib "$u1" 58 1,,4 sixbit:BIG 647064,,0 400 2 0 400001 100000073
	"$T10" poke "$u1" 59:0 ascii:SECON >/dev/null 2>&1
	"$T10" poke "$u0" 41:4 sixbit:BIG 647064,,34 >/dev/null 2>&1    # CUP 28 -> unit 0 blk 56
	# unit 0's MFD gains [2,2], whose CUP names unit 1
	"$T10" poke "$u0" 31:6 2,,2 654644,,64 >/dev/null 2>&1   # CUP 52 -> unit 1 blk 40
	# and SAT.SYS gains a unit-change pointer and unit 1's SAT block.  Only
	# the FIRST data pointer of the whole file covers a RIB; unit 1's run is
	# collected from its first pointer, not its second.
	"$T10" poke "$u0" 20:33 400000 100000024 100000025 400001 100000025 >/dev/null 2>&1
}

mkstr "$T/str.dsk"

# 26. The structure is recognised at all: name, unit, and the geometry that has
#     to be read correctly for anything else to work.
out=$("$T10" free "$T/str.dsk" 2>&1)
if [ -z "${out##*TEST*DSKT0*}" ]; then ok "HOM block: structure and unit name"; else no "HOM block: structure and unit name ($out)"; fi

# 27. The SAT: 64 clusters, the last 28 of them free.  This exercises the
#     computed words-per-SAT-block (ONCMOD's CMCWPS) -- with the wrong word
#     count the free total comes out wrong, not merely different.
got=$(echo "$out" | awk '/^clusters/{print $2" "$4}')
chk "SAT free-space accounting" "$got" "64 10"

# 28. The MFD lists its PPNs, in octal.
got=$("$T10" ls "$T/str.dsk" 2>/dev/null | tr '\n' ' ')
chk "ls lists the MFD" "$got" "[1,1] [1,4] [1,10] "

# 29. A UFD lists its files, name and extension.  Checked by presence rather
#     than by the whole listing: [1,4] gains entries as later tests need them,
#     and a check that breaks every time a fixture grows gets weakened to keep
#     it passing, which is how a test stops meaning anything.
got=$("$T10" ls "$T/str.dsk" '[1,4]' 2>/dev/null | grep -c '^HELLO\.TXT$')
chk "ls lists a UFD" "$got" "1"

# 30. Following the CUP to the RIB, the retrieval pointer to the data block, and
#     the 7-bit ASCII out of the words -- the whole path in one assertion.
got=$("$T10" cat "$T/str.dsk" '[1,4]HELLO.TXT' 2>/dev/null)
chk "cat reads a file end to end" "$got" "HELLOWORLDAGAINHERE!"

# 31. get writes WORDS by default, so the file's two words are 16 bytes, and
#     they round-trip back through the packing layer.
"$T10" get "$T/str.dsk" '[1,4]HELLO.TXT' "$T/hello.words" >/dev/null 2>&1
chk "get writes words, not characters" "$(wc -c < "$T/hello.words" | tr -d ' ')" "1040"
"$T10" get -a "$T/str.dsk" '[1,4]HELLO.TXT' "$T/hello.txt" >/dev/null 2>&1
chk "get -a writes text" "$(cat "$T/hello.txt")" "HELLOWORLDAGAINHERE!"

# 32. A PPN is OCTAL.  Two checks, because either alone can pass for the wrong
#     reason: 9 is not an octal digit at all, and [1,10] octal is a directory
#     that exists while [1,10] read as decimal is one that does not.  The second
#     is the one that catches a base-10 parser -- the first fails either way.
"$T10" ls "$T/str.dsk" '[1,9]' >/dev/null 2>&1 && no "PPN 9 is not an octal digit" || ok "PPN 9 is not an octal digit"
tmo 10 "$T10" ls "$T/str.dsk" '[1,10]' >/dev/null 2>&1
chk "PPN 9 is not octal" "$?" "0"

# 33. Refuse what cannot be named, rather than truncating to something that
#     collides with a real file.
"$T10" cat "$T/str.dsk" '[1,4]TOOLONGNAME.TXT' >/dev/null 2>&1 && no "over-long name refused" || ok "over-long name refused"
"$T10" cat "$T/str.dsk" '[1,4]HELLO.TOOLONG' >/dev/null 2>&1 && no "over-long extension refused" || ok "over-long extension refused"

# 34. An image with no HOM block is not a structure, and every structure command
#     has to say so rather than read whatever block 1 happens to hold.
mkimg "$T/nohom.dsk" 16
for c in ls free; do
	tmo 10 "$T10" $c "$T/nohom.dsk" >/dev/null 2>&1; rc=$?
	if [ $rc -ne 0 ] && ! died $rc; then :; else no "$c refuses an image with no HOM block (rc=$rc)"; fi
done
ok "structure commands refuse an image with no HOM block"

# 35. Corruption must produce a message, not a crash -- and under `make test-san`
#     this is where an over-read would show up.  Each of these breaks one field
#     the reader has to bound: the retrieval pointer, the directory length, and
#     the RIB chain (made to point at itself).
for spec in "50:33 400000 177777777777" "40:5 777777777777" "50:28 62"; do
	cp "$T/str.dsk" "$T/bad.dsk"
	set -- $spec
	loc=$1; shift
	"$T10" poke "$T/bad.dsk" "$loc" "$@" >/dev/null 2>&1
	tmo 10 "$T10" ls -l "$T/bad.dsk" '[1,4]' >/dev/null 2>&1; rc=$?
	if died $rc; then no "corrupt $loc: reader died (rc=$rc)"; fi
	tmo 10 "$T10" cat "$T/bad.dsk" '[1,4]HELLO.TXT' >/dev/null 2>&1; rc=$?
	if died $rc; then no "corrupt $loc: cat died (rc=$rc)"; fi
done
ok "corrupt retrieval pointer / directory length / RIB chain do not crash"

# 36. A RIB chain that points at itself is a loop, and must be reported as one
#     rather than followed forever.  s5fs had four commands segfault on a cyclic
#     image and an fsck that could create the cycle.
#
#     RIBSIZ is enlarged as well as RIBXRA, and that is the point rather than
#     belt and braces: with the file's real 2-word length the reader has what it
#     was asked for after the first block and stops before it ever reaches the
#     chain -- which is correct, and means a cycle test that only sets RIBXRA
#     passes without exercising the guard at all.  It has to be made to walk.
cp "$T/str.dsk" "$T/loop.dsk"
"$T10" poke "$T/loop.dsk" 50:5 10000 >/dev/null 2>&1  # RIBSIZ: 4096 words
"$T10" poke "$T/loop.dsk" 50:28 62 >/dev/null 2>&1    # RIBXRA -> itself
out=$(tmo 10 "$T10" cat "$T/loop.dsk" '[1,4]HELLO.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*loop*}" ]; then
	ok "a self-referential RIB chain is reported as a loop"
else
	no "a self-referential RIB chain is reported as a loop (rc=$rc out=$out)"
fi

# 37. A directory whose RIBSIZ is longer than the blocks it can reach must be
#     reported, not padded out with whatever words follow.  Reading a directory
#     to the end of its ALLOCATION rather than its recorded length is the bug
#     that made a first version of this reader report 28 PPNs where there are 16
#     -- twelve of them decoded from stale words.
cp "$T/str.dsk" "$T/longdir.dsk"
"$T10" poke "$T/longdir.dsk" 40:5 4000 >/dev/null 2>&1   # [1,4] RIBSIZ = 2048 words
out=$(tmo 10 "$T10" ls "$T/longdir.dsk" '[1,4]' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*reachable*}" ]; then
	ok "a directory longer than its data is refused, not invented"
else
	no "a directory longer than its data is refused, not invented (rc=$rc out=$out)"
fi

# 38. The packing seam, end to end: the SAME structure, in a packing with two
#     words per nine bytes, read by the SAME structure layer with nothing above
#     image.c aware that anything changed.  A block here is 576 bytes, not 1024.
"$T10" repack -P dbd9 "$T/str.dsk" "$T/str.d9" >/dev/null 2>&1
got=$("$T10" ls -p dbd9 "$T/str.d9" 2>/dev/null | tr '\n' ' ')
chk "MFD reads through a dense packing" "$got" "[1,1] [1,4] [1,10] "
got=$("$T10" cat -p dbd9 "$T/str.d9" '[1,4]HELLO.TXT' 2>/dev/null)
chk "a file reads through a dense packing" "$got" "HELLOWORLDAGAINHERE!"
got=$("$T10" free -p dbd9 "$T/str.d9" 2>/dev/null | awk '/^clusters/{print $2" "$4}')
chk "the SAT reads through a dense packing" "$got" "64 10"

# 39. A file SHORTER than the unit its HOM block describes is not an error.  An
#     emulator may stop writing at the highest block ever used: unit 1 of a real
#     two-unit structure arrives 38,430 blocks short of its own HOM block's
#     claim, and everything in it reads.  Refusing to open it was this reader's
#     mistake, and this is the regression test for it.
head -c $((60 * 1024)) "$T/str.dsk" > "$T/short.dsk"
got=$("$T10" ls "$T/short.dsk" '[1,4]' 2>/dev/null | grep -c '^HELLO\.TXT$')
chk "a short file still reads" "$got" "1"
out=$("$T10" info "$T/short.dsk" 2>&1)
if [ -z "${out##*short file*4 of the 64*}" ]; then ok "info reports the missing blocks"; else no "info reports the missing blocks ($out)"; fi
# and a block that really is absent fails on its own, naming itself
out=$(tmo 10 "$T10" dump "$T/short.dsk" 63 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*past the end*}" ]; then
	ok "an absent block fails its own read"
else
	no "an absent block fails its own read (rc=$rc)"
fi

# 40. On a structure's SECOND unit the MFD is not there -- HOMMFD names a
#     structure-wide block that lives on unit 0.  Following it anyway lands on
#     whatever happens to be at that offset, which is how a real two-unit pack
#     produced "block 115490 is not a RIB" instead of an explanation.
cp "$T/str.dsk" "$T/unit1.dsk"
"$T10" poke "$T/unit1.dsk" 1:8 1 >/dev/null 2>&1        # HOMLUN = 1
out=$(tmo 10 "$T10" ls "$T/unit1.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no unit 0*}" ]; then
	ok "a secondary unit alone is not a structure"
else
	no "a secondary unit alone is not a structure (rc=$rc out=$out)"
fi

# 41. info describes a structure from its HOM block, and says plainly when there
#     is not one rather than guessing from six characters at block 1.
out=$("$T10" info "$T/str.dsk" 2>&1)
if [ -z "${out##*structure     TEST, unit DSKT0*}" ]; then ok "info reads the structure"; else no "info reads the structure"; fi
out=$("$T10" info "$T/nohom.dsk" 2>&1)
if [ -z "${out##*structure     none*}" ]; then ok "info says when there is no structure"; else no "info says when there is no structure"; fi

# ---------------------------------------------------------- multi-unit

mkstr2 "$T/u0.dsk" "$T/u1.dsk"

# 42. Both units, given in either order: each says which one it is, so the
#     caller cannot get it wrong and does not have to know.
got=$("$T10" free -u "$T/u1.dsk" "$T/u0.dsk" 2>&1 | awk '/^structure/{print $2" "$3}')
chk "two units make one structure" "$got" "TEST, 2"
got=$("$T10" free -u "$T/u0.dsk" "$T/u1.dsk" 2>&1 | awk '/^structure/{print $2" "$3}')
chk "the order they are given in does not matter" "$got" "TEST, 2"
# Options come before the image -- POSIX getopt order, which these are built
# for.  A -u after the image is a usage error, and saying only "usage:" leaves
# the reader to work out which of several things was wrong.
out=$("$T10" free "$T/u0.dsk" -u "$T/u1.dsk" 2>&1)
if [ -z "${out##*came after the image*}" ]; then ok "an option after the image is explained"; else no "an option after the image is explained ($out)"; fi

# 43. The SAT is per unit and the totals add up: unit 0 has 10 free clusters of
#     64 and unit 1 has 28, so the structure has 128 clusters and 38 free.
#     Getting the per-unit "skip the RIB pointer" wrong makes unit 1 read the
#     wrong SAT block, or none, and this is what says so.
got=$("$T10" free -u "$T/u1.dsk" "$T/u0.dsk" 2>&1 | awk '/^clusters/{print $2" "$4}')
# 31 free, not 38: unit 1's SAT now marks the seven clusters its own files sit
# in, which it used to call free.
chk "the SAT is summed over both units" "$got" "128 31"

# 44. A directory on unit 1, reached by a CUP that encodes the unit.
got=$("$T10" ls -u "$T/u1.dsk" "$T/u0.dsk" 2>/dev/null | tr '\n' ' ')
chk "the MFD lists the unit-1 directory too" "$got" "[1,1] [1,4] [1,10] [2,2] "
got=$("$T10" ls -u "$T/u1.dsk" "$T/u0.dsk" '[2,2]' 2>/dev/null)
chk "a directory whose RIB is on unit 1" "$got" "UNIT1.TXT"
got=$("$T10" cat -u "$T/u1.dsk" "$T/u0.dsk" '[2,2]UNIT1.TXT' 2>/dev/null)
chk "a file whose RIB is on unit 1" "$got" "SECONDUNIT"

# 44b. A file whose RIB is on unit 0 and whose DATA is on unit 1.  This is the
#      case the unit-change pointer exists for, and the only one that can tell a
#      reader which honours it from one which does not.
got=$("$T10" cat -u "$T/u1.dsk" "$T/u0.dsk" '[1,4]CROSS.TXT' 2>/dev/null)
chk "a file whose data is on the other unit" "$got" "CROSSUNITS"

# 44c. A RIB chain that crosses units: RIBXRA is a structure-wide block number,
#      so the second RIB of this file is unit 1 block 58 = structure block 122.
#      This is also the only test of multi-RIB chaining -- no sample structure
#      has a file long enough to need one.
got=$("$T10" cat -u "$T/u1.dsk" "$T/u0.dsk" '[1,4]BIG.TXT' 2>/dev/null)
chk "a RIB chain that crosses units" "$got" "FIRSTSECON"

# 44d. AND NOW WRITING ONE.  This writer used to demand a single contiguous run
#      of clusters on a single unit and refuse otherwise, so a structure with
#      plenty of free space but none of it in one piece could not take a file at
#      all -- and a multi-unit structure could be read but never filled past its
#      largest free run.  It gathers extents now, unit by unit, and emits a
#      unit-change pointer whenever the unit changes: the same word the reader
#      above has always decoded.
#
#      This fixture has ten free clusters on unit 0, in runs of 8 and 2, and
#      twenty-one on unit 1, in runs of 4, 8, 3, 2 and 4.  A file needing twenty
#      clusters therefore fits in NO single run on EITHER unit, and only a
#      writer that gathers extents across both can place it.
cp "$T/u0.dsk" "$T/su0.dsk"; cp "$T/u1.dsk" "$T/su1.dsk"
: > "$T/span.txt"
i=0
while [ $i -lt 190 ]; do
	printf 'STRADDLE LINE %04d OF A FILE THAT CANNOT FIT ON ONE UNIT.\n' $i >> "$T/span.txt"
	i=$((i + 1))
done
out=$(tmo 60 "$T10" put -a -u "$T/su1.dsk" "$T/su0.dsk" '[1,4]SPAN.TXT' "$T/span.txt" 2>&1)
rc=$?
if [ $rc -eq 0 ]; then ok "a file too big for either unit is written across both"
else no "a file too big for either unit is written across both (rc=$rc): $out"; fi
chk "and it reads back byte for byte" \
    "$("$T10" cat -u "$T/su1.dsk" "$T/su0.dsk" '[1,4]SPAN.TXT' 2>/dev/null | cmp -s - "$T/span.txt" \
       && echo same)" "same"
# The proof that it really straddles: a second unit-change pointer in the RIB.
# Every RIB opens with one for its own unit; a file on one unit has exactly that
# one, and this must have two.
srb=$("$T10" ls -l -u "$T/su1.dsk" "$T/su0.dsk" '[1,4]' | grep '^SPAN\.TXT' | sed 's/.*RIB //' \
      | awk '{print $1}')
chk "its RIB carries a second unit-change pointer, for unit 1" \
    "$("$T10" dump -z -w 33 -n 40 "$T/su0.dsk" "$srb" | awk '$2=="000000400001"' | wc -l | tr -d ' ')" \
    "1"
# ...and the independent checker finds no allocation fault, which means it also
# recomputed a checksum for EVERY pointer and not just the first.  It is not
# asked for a clean bill overall: this fixture carries NOTDIR.SFD on purpose, a
# file that calls itself a directory without being one, and `check` says so.
alloc_faults() {
	tmo 60 "$T10" check -u "$T/su1.dsk" "$T/su0.dsk" 2>&1 |
		grep -cE 'claimed twice|not marked in the SAT|is not a RIB|checksum' | tr -d ' '
}
chk "and no block of it is double-claimed or unmarked" "$(alloc_faults)" "0"
# Deleting it has to free clusters on BOTH units.  freecb used to ignore every
# unit but the file's first, which would have leaked all of unit 1's.
# /^clusters/ and not /clusters/: the SAT summary line also has the word in it,
# and awk then prints two values.
before=$("$T10" free -u "$T/su1.dsk" "$T/su0.dsk" | awk '/^clusters/{print $4}')
tmo 60 "$T10" del -u "$T/su1.dsk" "$T/su0.dsk" '[1,4]SPAN.TXT' >/dev/null 2>&1
after=$("$T10" free -u "$T/su1.dsk" "$T/su0.dsk" | awk '/^clusters/{print $4}')
chk "deleting it frees the clusters on both units" "$(( after - before ))" "20"
chk "and none after the delete either" "$(alloc_faults)" "0"

# 45. With unit 1 missing, the entry that needs it is refused BY NAME.  Reading
#     the CUP as though it were unit 0's block number would land on a real block
#     and quietly return the wrong file.
out=$(tmo 10 "$T10" cat "$T/u0.dsk" '[2,2]UNIT1.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*logical unit 1*}" ]; then
	ok "a missing unit is named, not guessed at"
else
	no "a missing unit is named, not guessed at (rc=$rc out=$out)"
fi

# 46. Sets that are not a structure are refused, each for its own reason.
out=$(tmo 10 "$T10" ls "$T/u1.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no unit 0*}" ]; then ok "unit 1 alone is not a structure"; else no "unit 1 alone is not a structure ($out)"; fi
out=$(tmo 10 "$T10" ls -u "$T/u0.dsk" "$T/u0.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*both call themselves*}" ]; then ok "the same unit twice is refused"; else no "the same unit twice is refused ($out)"; fi
cp "$T/u1.dsk" "$T/other.dsk"
"$T10" poke "$T/other.dsk" 1:4 sixbit:OTHER >/dev/null 2>&1   # a different HOMSNM
out=$(tmo 10 "$T10" ls -u "$T/other.dsk" "$T/u0.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*belongs to structure OTHER*}" ]; then ok "a unit of another structure is refused"; else no "a unit of another structure is refused ($out)"; fi

# 47. Whichever unit it is read from, the single-unit path is unchanged: unit 0
#     on its own is still a perfectly good one-unit structure for everything
#     that does not reach across.
got=$("$T10" cat "$T/u0.dsk" '[1,4]HELLO.TXT' 2>/dev/null)
chk "unit 0 alone still reads its own files" "$got" "HELLOWORLDAGAINHERE!"

# 48. Units of DIFFERENT sizes.  Nothing in the addressing divides by a unit
#     size to find a unit -- a CUP splits by the structure-wide STRSCU, RIBXRA
#     carries its own unit field, and the HOM block's file table is unit 0 --
#     so a smaller second unit is not a special case.  It was refused until the
#     conversions were read in the monitor source rather than inferred.
cp "$T/u0.dsk" "$T/m0.dsk"; cp "$T/u1.dsk" "$T/m1.dsk"
# HOMSCU 32 -> 30, so unit 1 is 60 blocks against unit 0's 64.  Not smaller
# than its own contents: everything this fixture puts on unit 1 is below 60.
"$T10" poke "$T/m1.dsk" 1:13 36 >/dev/null 2>&1
got=$("$T10" free -u "$T/m1.dsk" "$T/m0.dsk" 2>&1 | awk '/^  unit 1 /{print $4}')
chk "a smaller second unit is accepted" "$got" "60"
got=$("$T10" cat -u "$T/m1.dsk" "$T/m0.dsk" '[2,2]UNIT1.TXT' 2>/dev/null)
chk "and its files still read" "$got" "SECONDUNIT"
# ...and a pointer past the end of the SMALLER unit is caught against that
# unit's own size, not unit 0's.  CUP 61 -> unit 1, super-cluster 29, block 58;
# raise it to 62 -> block 60, which unit 1 (60 blocks) no longer has.
cp "$T/m0.dsk" "$T/mb.dsk"
"$T10" poke "$T/mb.dsk" 31:5 654644,,76 >/dev/null 2>&1     # CUP 62 -> unit 1 blk 60
out=$(tmo 10 "$T10" ls -l -u "$T/m1.dsk" "$T/mb.dsk" 2>&1); rc=$?
if [ -z "${out##*past the end of unit 1*}" ]; then
	ok "a pointer past the smaller unit is bounded by that unit"
else
	no "a pointer past the smaller unit is bounded by that unit (rc=$rc out=$out)"
fi

# 49. A compressed file pointer whose super-cluster remainder is zero resolves
#     to block 0 of a unit, which CFP2BK rejects outright:
#     `JUMPE T2,CPOPJ ;BLOCK 0 IS ILLEGAL`.
cp "$T/u0.dsk" "$T/cup0.dsk"
"$T10" poke "$T/cup0.dsk" 31:3 654644,,40 >/dev/null 2>&1    # CUP 32 = 1*32, remainder 0
out=$(tmo 10 "$T10" ls -u "$T/u1.dsk" "$T/cup0.dsk" '[1,4]' 2>&1); rc=$?
# Match the specific wording, not "block 0" -- "unit 1 block 0 is not a RIB"
# contains that too, and this check passed on it while the guard was absent.
if [ $rc -ne 0 ] && [ -z "${out##*front of unit*}" ]; then
	ok "a CUP resolving to block 0 is refused"
else
	no "a CUP resolving to block 0 is refused (rc=$rc out=$out)"
fi

# ------------------------------------------------ sub-file directories

# 50. An SFD is reached by naming it after the PPN.  138 of them on the
#     reference structure hold 1,524 files that were unreachable without this.
got=$("$T10" ls "$T/str.dsk" '[1,4,SUB]' 2>/dev/null | tr '\n' ' ')
chk "an SFD lists its contents" "$got" "INNER.TXT DEEP.SFD "
got=$("$T10" cat "$T/str.dsk" '[1,4,SUB]INNER.TXT' 2>/dev/null)
chk "a file inside an SFD" "$got" "INNERFILE!"

# 50b. Two entries may share a name and differ only in extension: SUB.TXT is a
#      plain file listed BEFORE SUB.SFD.  Only name AND extension identify one.
got=$("$T10" cat "$T/str.dsk" '[1,4]SUB.TXT' 2>/dev/null)
chk "a file sharing a name with an SFD" "$got" "PLAINFILE!"

# 51. And they nest.  The reference structure has SFDs inside SFDs.
got=$("$T10" ls "$T/str.dsk" '[1,4,SUB,DEEP]' 2>/dev/null)
chk "a nested SFD" "$got" "DEEPF.TXT"
got=$("$T10" cat "$T/str.dsk" '[1,4,SUB,DEEP]DEEPF.TXT' 2>/dev/null)
chk "a file two levels down" "$got" "DEEPFILE!!"

# 52. The nesting is bounded by the monitor's own MAXLVL of 5, and that is
#     enforced rather than trusted: it bounds what the monitor WRITES, not what
#     a corrupt image can contain.
out=$("$T10" ls "$T/str.dsk" '[1,4,A,B,C,D,E,F]' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*MAXLVL*}" ]; then ok "SFD nesting is bounded"; else no "SFD nesting is bounded ($out)"; fi

# 53. A file that merely calls itself .SFD is not a directory.  Walking one as
#     though it held entries reads its data as name/extension pairs.
out=$("$T10" ls "$T/str.dsk" '[1,4,NOTDIR]' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*not a directory*}" ]; then
	ok "a non-directory named .SFD is refused"
else
	no "a non-directory named .SFD is refused (rc=$rc out=$out)"
fi

# 54. A name that is not there says so, rather than reporting an empty directory.
out=$("$T10" ls "$T/str.dsk" '[1,4,NOSUCH]' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no sub-file directory*}" ]; then
	ok "a missing SFD is named"
else
	no "a missing SFD is named (rc=$rc out=$out)"
fi

# ------------------------------------------------------------- checker

# `check` shares no interpretation code with the reader, so a clean check is
# evidence rather than the reader agreeing with itself.  The fixture carries one
# deliberate hazard -- NOTDIR.SFD, a file named like a directory -- so the clean
# case removes that entry rather than pretending it is not a problem.
cp "$T/str.dsk" "$T/ck.dsk"
"$T10" poke "$T/ck.dsk" 41:10 0 0 >/dev/null 2>&1     # drop the NOTDIR entry

# 55. A structure this reader believes in must also survive an independent walk.
out=$(tmo 30 "$T10" check "$T/ck.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ "$(echo "$out" | tail -1)" = clean ]; then
	ok "check is clean on a good structure"
else
	no "check is clean on a good structure (rc=$rc): $(echo "$out" | grep '^  ' | head -3)"
fi

# 56. And it has to be able to FAIL.  A checker that cannot is decoration, so
#     each of these breaks one thing and asserts it is named.
ckfail() { # ckfail <what> <poke args...> <expected text>
	_what=$1; shift; _want=$1; shift
	cp "$T/ck.dsk" "$T/bad.dsk"
	"$T10" poke "$T/bad.dsk" "$@" >/dev/null 2>&1
	_out=$(tmo 30 "$T10" check "$T/bad.dsk" 2>&1); _rc=$?
	if [ $_rc -ne 0 ] && ! died $_rc && [ -z "${_out##*$_want*}" ]; then
		ok "check catches $_what"
	else
		no "check catches $_what (rc=$_rc): $(echo "$_out" | tail -2 | tr '\n' ' ')"
	fi
}
ckfail "a RIB that is not one"        "is not a RIB"           50:126 0
ckfail "a RIB naming a different file" "calls the file something else" 50:2 sixbit:WRONG
ckfail "RIBALC disagreeing with the pointers" "RIBALC says" 50:9 100
ckfail "a used cluster marked free"   "not marked in the SAT"  21:0 0
ckfail "a corrupt redundant HOM block" "differ in"             10:12 7
ckfail "a directory whose RIPDIR is clear" "RIPDIR is clear"   40:15 0
ckfail "a RIB chain that loops"        "loops back"            50:28 62

# 57. Two directory entries pointing at the same file is cross-linking, which is
#     what an allocation audit exists to find.
cp "$T/ck.dsk" "$T/xlink.dsk"
"$T10" poke "$T/xlink.dsk" 41:10 sixbit:COPY 647064,,31 >/dev/null 2>&1  # a 2nd name for HELLO.TXT
out=$(tmo 30 "$T10" check "$T/xlink.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*claimed twice*}" ]; then
	ok "check catches cross-linked blocks"
else
	no "check catches cross-linked blocks (rc=$rc): $(echo "$out" | tail -2 | tr '\n' ' ')"
fi

# 58. The MFD lists ITSELF -- [1,1] is the MFD -- so a walk without a guard
#     re-enters it at every level and reports the structure as claimed several
#     times over.  It did, on the first run against a real disk: 1,110,346
#     problems, all of them the checker's own fault.
out=$(tmo 30 "$T10" check "$T/ck.dsk" 2>&1)
chk "the MFD naming itself is walked once" "$(echo "$out" | grep -c 'claimed twice')" "0"

# 59. A checker whose output is proportional to the damage is least usable on
#     the structure that needs it most.  Wiping the whole SAT makes EVERY
#     cluster of every file a finding -- 20 here, 27,090 on the reference pack
#     -- so the per-cluster listing stops after ten and the rest are counted.
#     The cap is on that one listing, not on the output as a whole: every other
#     finding names a different file or entry, and a global cap would let a
#     flood of one kind bury a single instance of another.
cp "$T/ck.dsk" "$T/flood.dsk"
"$T10" poke "$T/flood.dsk" 21:0 0 0 >/dev/null 2>&1     # every cluster now reads free
out=$(tmo 30 "$T10" check "$T/flood.dsk" 2>&1); rc=$?
listed=$(echo "$out" | grep -c 'is used but not marked in the SAT')
chk "the per-cluster SAT listing stops at ten" "$listed" "10"
chk "and says it stopped" \
    "$(echo "$out" | grep -c 'counted, not listed')" "1"
# The COUNT is not capped -- it comes from a sweep over the clusters rather than
# from the listing, so the two cannot drift apart.
chk "while every missing cluster is still counted" \
    "$(echo "$out" | grep -c '^20 clusters are used by a file but not marked in the SAT$')" "1"
chk "and counted as problems" "$(echo "$out" | grep -c '^20 problems$')" "1"
if [ $rc -ne 0 ] && ! died $rc; then ok "a wiped SAT fails the check"
else no "a wiped SAT fails the check (rc=$rc)"; fi


# 60. A HOM block implying more words of SAT bits than a block can hold.
#     ONCMOD's CMCWPS derives that count from HOMSCU, HOMBSC, HOMBPC and HOMSPU
#     -- four words off the disk -- so a damaged one makes the SAT reader walk
#     off the end of the block it just read.  The corruption fuzzer found this
#     in `free`; both readers had it, and neither is allowed to have it again.
#     HOMSCU 20000 makes the unit 16,384 blocks and wps 456, against a 128-word
#     block.  The unit file stays 64 blocks long, which is legal on its own.
cp "$T/str.dsk" "$T/bigsat.dsk"
"$T10" poke "$T/bigsat.dsk" 1:13 20000 >/dev/null 2>&1
"$T10" poke "$T/bigsat.dsk" 10:13 20000 >/dev/null 2>&1   # and the redundant copy
out=$(tmo 30 "$T10" free "$T/bigsat.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*more than the 128 words*}" ]; then
	ok "a SAT wider than a block is refused, not read"
else
	no "a SAT wider than a block is refused, not read (rc=$rc): $out"
fi
out=$(tmo 30 "$T10" check "$T/bigsat.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*more than the 128 a block holds*}" ]; then
	ok "check says so too, in its own code"
else
	no "check says so too, in its own code (rc=$rc): $(echo "$out" | tail -2 | tr '\n' ' ')"
fi

# 60c. A HOM block claiming more SAT blocks than the unit has blocks.  HOMSPU is
#      the length of an array the WRITER allocates one entry per SAT block in, so
#      unlike the two above this one is not about reading past anything -- a damaged
#      value asks for the memory.  The corruption fuzzer produced 64,432,901,903 SAT
#      blocks on a 64-block unit, which came back as "out of memory": true of the
#      allocator and the wrong thing to say about the disk.  A SAT block is a block,
#      so the bound is the structure's own invariant.
cp "$T/str.dsk" "$T/bigspu.dsk"
printf 'HELLO\n' > "$T/spu.txt"
"$T10" poke "$T/bigspu.dsk" 1:25 4000000 >/dev/null 2>&1      # HOMSPU, octal 031
"$T10" poke "$T/bigspu.dsk" 10:25 4000000 >/dev/null 2>&1     # and the redundant copy
for _cmd in ls check free; do
	out=$(tmo 30 "$T10" $_cmd "$T/bigspu.dsk" 2>&1); rc=$?
	if ! died $rc && [ -z "${out##*SAT blocks*}" ]; then
		ok "$_cmd names a HOM block claiming more SAT blocks than the unit has"
	else
		no "$_cmd names a HOM block claiming more SAT blocks than the unit has (rc=$rc): $(echo "$out" | head -1)"
	fi
done
# The writer is the one that allocated per SAT block, so it gets asked too.
out=$(tmo 30 "$T10" put -a "$T/bigspu.dsk" '[1,4]NOPE.TXT' "$T/spu.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*SAT blocks*}" ]; then
	ok "and put refuses it by name rather than asking for the memory"
else
	no "and put refuses it by name rather than asking for the memory (rc=$rc): $out"
fi

# 60b. A HOM block claiming a unit bigger than any disk.  `nblocks` is HOMBSC *
#      HOMSCU, and their product sizes a byte-per-block map of who claims what --
#      so a damaged HOM block does not read past anything, it asks for the memory.
#      The corruption fuzzer produced one wanting 0x99120007e0 blocks, which is a
#      657 GB allocation and an abort instead of a report.  Poked here as a value
#      that cannot be mistaken for a real disk, and the point of the check is that
#      it comes back as PROSE and a non-zero exit.
cp "$T/str.dsk" "$T/hugeunit.dsk"
# HOMBSC is 2 here, so HOMSCU 400000000 octal makes the unit 134,217,728 blocks
# -- 137 GB, and 64 blocks of file.
"$T10" poke "$T/hugeunit.dsk" 1:13 400000000 >/dev/null 2>&1
"$T10" poke "$T/hugeunit.dsk" 10:13 400000000 >/dev/null 2>&1  # and the redundant copy
out=$(tmo 30 "$T10" check "$T/hugeunit.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*past the 64000000 this checks*}" ]; then
	ok "a unit claiming more blocks than any disk is reported, not allocated for"
else
	no "a unit claiming more blocks than any disk is reported, not allocated for (rc=$rc): $(echo "$out" | tail -2 | tr '\n' ' ')"
fi
# And the bound is on the CLAIM, never on the file's size: a unit that arrives
# short of what its HOM block says is ordinary and still checks.
out=$(tmo 30 "$T10" check "$T/short.dsk" 2>&1); rc=$?
if ! died $rc && [ -z "${out##*checking*}" ]; then
	ok "while a merely short image still gets checked"
else
	no "while a merely short image still gets checked (rc=$rc): $out"
fi

# ---------------------------------------------------------------------------
# manifest / verify.  A fingerprint of a structure, and a diff against one.
# ---------------------------------------------------------------------------

# 61. The walk covers everything reachable and nothing twice.  NOTDIR.SFD is a
#     FILE here -- RIPDIR is clear in its RIB -- so a walk that trusts the
#     extension descends into it and the count is wrong.
"$T10" manifest "$T/str.dsk" > "$T/str.mf" 2>"$T/mf.err"; rc=$?
chk "manifest exits 0 on a good structure" "$rc" "0"
chk "manifest says nothing on stderr" "$(wc -c < "$T/mf.err" | tr -d ' ')" "0"
chk "manifest lists every directory" \
    "$(grep -c '^d ' "$T/str.mf")" "5"
chk "manifest lists every file" \
    "$(grep -c '^f ' "$T/str.mf")" "5"
# The MFD lists ITSELF as [1,1].  Without a guard the walk re-enters it forever;
# with a guard but no record it vanishes.  Exactly one line.
chk "the MFD appears exactly once" \
    "$(grep -c '\[1,1\]$' "$T/str.mf")" "1"
chk "a file whose RIPDIR is clear stays a file" \
    "$(grep -c '^f .* \[1,4\]NOTDIR\.SFD$' "$T/str.mf")" "1"
chk "an SFD two deep is reached" \
    "$(grep -c '^f .* \[1,4,SUB,DEEP\]DEEPF\.TXT$' "$T/str.mf")" "1"

# 62. The first line is a magic string, and verify insists on it.  Without that,
#     verifying against the wrong file reports every file on the structure as
#     missing -- which reads like a catastrophe rather than a typo.
chk "the manifest identifies itself" "$(head -1 "$T/str.mf")" "# t10fs manifest 1"
echo "hello" > "$T/not.mf"
out=$(tmo 30 "$T10" verify "$T/str.dsk" "$T/not.mf" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*is not a manifest*}" ]; then
	ok "verify refuses a file that is not a manifest"
else
	no "verify refuses a file that is not a manifest (rc=$rc): $out"
fi

# 63. A structure verifies against its own fingerprint.
out=$(tmo 30 "$T10" verify "$T/str.dsk" "$T/str.mf" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ "$out" = "0 differences" ]; then
	ok "a structure verifies against its own manifest"
else
	no "a structure verifies against its own manifest (rc=$rc): $out"
fi

# 64. THE PROPERTY THE DESIGN EXISTS FOR.  `repack` rewrites every byte of the
#     image and no word of it.  A byte-wise checksum -- the obvious one, and the
#     one s5fs uses because a Unix file IS bytes -- would report every file as
#     changed here.  The checksum is over 36-bit words, so it does not.
"$T10" repack -f -P dbd9 "$T/str.dsk" "$T/str.dbd9" >/dev/null 2>&1
out=$(tmo 30 "$T10" verify -p dbd9 "$T/str.dbd9" "$T/str.mf" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ "$out" = "0 differences" ]; then
	ok "a manifest survives repacking into another word packing"
else
	no "a manifest survives repacking into another word packing (rc=$rc): $out"
fi

# 65. And it has to be able to notice.  One word of one file.
#     (grep -F, not ${x##*pat*}: a PPN is full of glob metacharacters, and
#     `[1,4]` as a pattern matches ONE character out of `1`, `,` and `4`.)
cp "$T/str.dsk" "$T/mfbad.dsk"
"$T10" poke "$T/mfbad.dsk" 51:0 777777777777 >/dev/null 2>&1
out=$(tmo 30 "$T10" verify "$T/mfbad.dsk" "$T/str.mf" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && printf '%s' "$out" | grep -qF '! [1,4]HELLO.TXT (contents differ)'; then
	ok "verify names the file whose contents changed"
else
	no "verify names the file whose contents changed (rc=$rc): $out"
fi

# 66. A file the manifest has and the image does not, and the reverse.
cp "$T/str.dsk" "$T/mfgone.dsk"
"$T10" poke "$T/mfgone.dsk" 41:10 0 0 >/dev/null 2>&1     # drop the NOTDIR entry
out=$(tmo 30 "$T10" verify "$T/mfgone.dsk" "$T/str.mf" 2>&1); rc=$?
if [ $rc -ne 0 ] && printf '%s' "$out" | grep -qF -- '- [1,4]NOTDIR.SFD'; then
	ok "verify reports a file the image no longer has"
else
	no "verify reports a file the image no longer has (rc=$rc): $out"
fi
"$T10" manifest "$T/mfgone.dsk" > "$T/gone.mf" 2>/dev/null
out=$(tmo 30 "$T10" verify "$T/str.dsk" "$T/gone.mf" 2>&1); rc=$?
if [ $rc -ne 0 ] && printf '%s' "$out" | grep -qF -- '+ [1,4]NOTDIR.SFD'; then
	ok "verify reports a file the manifest does not have"
else
	no "verify reports a file the manifest does not have (rc=$rc): $out"
fi

# 67. RIBALC is RECORDED and not COMPARED, on purpose: how many blocks a file
#     occupies is a property of the pack's geometry, not of the file.  The same
#     file on a pack with a different cluster size legitimately differs.  This is
#     the same call s5fs makes about mtime, and it has to be a test or the next
#     person "fixes" it.
cp "$T/str.dsk" "$T/mfalc.dsk"
"$T10" poke "$T/mfalc.dsk" 50:9 100 >/dev/null 2>&1        # HELLO.TXT's RIBALC
chk "a changed RIBALC shows in the manifest" \
    "$(( $("$T10" manifest "$T/mfalc.dsk" 2>/dev/null | grep -c '^f 130 64 ') ))" "1"
out=$(tmo 30 "$T10" verify "$T/mfalc.dsk" "$T/str.mf" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ "$out" = "0 differences" ]; then
	ok "...and is not held against it"
else
	no "...and is not held against it (rc=$rc): $out"
fi

# 68. A path out of the manifest has to be a path back in.  `manifest` writes
#     the name and `cat` parses it, and if those two ever disagree about octal
#     or about SFD nesting the fingerprint names files nobody can open.
pth=$(awk '$5 ~ /DEEPF/ { print $5 }' "$T/str.mf")
chk "the manifest names a nested file the way ls does" "$pth" "[1,4,SUB,DEEP]DEEPF.TXT"
out=$(tmo 30 "$T10" cat "$T/str.dsk" "$pth" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ -n "$out" ]; then
	ok "and cat opens what the manifest named"
else
	no "and cat opens what the manifest named (rc=$rc): $out"
fi

# 69. A subtree, rather than the whole structure.
"$T10" manifest "$T/str.dsk" '[1,4,SUB]' > "$T/sub.mf" 2>/dev/null
chk "manifest of a subtree covers it" "$(grep -c 'INNER\|DEEPF' "$T/sub.mf")" "2"
chk "and stops at it" "$(grep -c 'HELLO' "$T/sub.mf")" "0"

# 70. A unit-change pointer names its unit in SIX bits, so it can say 63 -- and
#     COMMOD's LIMNUS really does allow that many units.  This build handles 8,
#     and the callbacks index st->units with whatever the pointer said.  The SAT
#     walk read st->units[20].nblocks straight out of bounds; the block walk
#     happened to be safe only because t10_clu_block checks its own argument.
#     Found by the field-aware fuzzer setting HOMCNP, which changes how wide the
#     count field is and so turns ordinary pointers into unit changes.
cp "$T/str.dsk" "$T/farunit.dsk"
"$T10" poke "$T/farunit.dsk" 20:35 24 >/dev/null 2>&1   # count 0, low six bits = 20
out=$(tmo 30 "$T10" free "$T/farunit.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc && [ -z "${out##*names logical unit 20*}" ]; then
	ok "a unit-change pointer past the last unit is refused"
else
	no "a unit-change pointer past the last unit is refused (rc=$rc): $out"
fi

# ---------------------------------------------------------------------------
# The writer.  PLAN.md's acceptance test for this phase is one sentence --
# "every mutating flow ends `check` clean" -- and `check` shares no code with
# write.c, so that is evidence rather than the writer agreeing with itself.
# ---------------------------------------------------------------------------

# 71. The retrieval pointer checksum, FILIO.MAC CHKST1.  Folded: take the low S
#     bits, shift them off, add them back, repeat until nothing is left.  These
#     are computed by hand from the algorithm, not captured from the code, so
#     they fail if the fold is reversed or the width is taken from the wrong
#     field.  S is 9 here (the fixture's HOMCKP is 171100,,3).
#       0                 -> 0
#       1                 -> 1
#       777               -> 777          (one byte, nothing to fold)
#       1000              -> 1            (0001 shifted down, 0 added back)
#       777777777777      -> 777
#     ...and two that only the FOLD gets right -- without the add-back they
#     give 777 and 400 instead, which is what makes them worth testing:
#       777776            -> 776
#       400400400400      -> 2
cp "$T/ck.dsk" "$T/wr.dsk"
chk "checksum of zero"        "$("$T10" cksum "$T/wr.dsk" 0 2>&1)"            "0"
chk "checksum of one"         "$("$T10" cksum "$T/wr.dsk" 1 2>&1)"            "1"
chk "checksum of one byte"    "$("$T10" cksum "$T/wr.dsk" 777 2>&1)"          "777"
chk "checksum folds"          "$("$T10" cksum "$T/wr.dsk" 1000 2>&1)"         "1"
chk "checksum folds four ways" "$("$T10" cksum "$T/wr.dsk" 777777777777 2>&1)" "777"
chk "checksum folds the carry back" "$("$T10" cksum "$T/wr.dsk" 777776 2>&1)"       "776"
chk "checksum folds every byte"     "$("$T10" cksum "$T/wr.dsk" 400400400400 2>&1)" "2"

# 72. A file written by this code, read back by the reader and accepted by the
#     checker.  Three independent implementations of the format have to agree
#     before this passes.
printf 'HELLO WRITER\n' > "$T/host.txt"
out=$(tmo 60 "$T10" put -a "$T/wr.dsk" '[1,4]NEW.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "put writes a file"; else no "put writes a file (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" check "$T/wr.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the structure still checks clean"
else no "and the structure still checks clean: $(echo "$out" | grep '^  ' | head -3)"; fi
chk "and cat reads it back" "$("$T10" cat "$T/wr.dsk" '[1,4]NEW.TXT' 2>/dev/null)" "HELLO WRITER"
chk "and ls lists it" "$("$T10" ls "$T/wr.dsk" '[1,4]' 2>/dev/null | grep -c '^NEW\.TXT$')" "1"

# 73. The two RIBs.  TOPS-10 writes a redundant copy of every RIB out of the
#     file's own allocation -- RIBALC counts "INCLUDING BOTH RIBS" -- and a
#     writer that skips it makes files that read correctly here and are not what
#     the monitor makes.  The reader has to skip BOTH, which it can only do by
#     recognising them, so writing one is not detectably wrong until it is.
n=$("$T10" ls -l "$T/wr.dsk" '[1,4]' 2>/dev/null | awk -F'\t' '/^NEW.TXT/{print $3}')
chk "RIBALC counts both RIBs and the data" "$n" "3 blocks"

# 73b. The REDUNDANT RIB, written where the monitor writes one -- at the end of
#      the file's own allocation.  Nothing above notices if it is missing: the
#      block is still allocated, still claimed, and RIBALC still adds up, so a
#      writer that skips it produces files this reader reads happily and the
#      monitor would not recognise.  It has to be asserted directly.
rb=$("$T10" put -a "$T/wr.dsk" '[1,4]TWO.TXT' "$T/host.txt" 2>/dev/null | sed 's/.*block //')
chk "the primary RIB carries CODRIB" \
    "$("$T10" dump -w 126 -n 1 "$T/wr.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $3}')" \
    "000000,,777777"
chk "and so does the redundant copy at the end of the allocation" \
    "$("$T10" dump -w 126 -n 1 "$T/wr.dsk" "$((rb + 2))" 2>/dev/null | awk 'NR==2{print $3}')" \
    "000000,,777777"
chk "which identifies itself as its own block" \
    "$("$T10" dump -w 127 -n 1 "$T/wr.dsk" "$((rb + 2))" 2>/dev/null | awk 'NR==2{print $2}')" \
    "$(printf '%012o' $((rb + 2)))"
chk "a written RIB opens with a unit-change pointer" \
    "$("$T10" dump -w 33 -n 1 "$T/wr.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}')" \
    "000000400000"
"$T10" del "$T/wr.dsk" '[1,4]TWO.TXT' >/dev/null 2>&1

# 73c. And a wrong checksum is caught, which is what makes "check clean" a
#      statement about the writer's checksums rather than about nothing.
cp "$T/wr.dsk" "$T/cks.dsk"
"$T10" put -a "$T/cks.dsk" '[1,4]CK.TXT' "$T/host.txt" >/dev/null 2>&1
rb=$("$T10" ls -l "$T/cks.dsk" '[1,4]' 2>/dev/null | awk -F'\t' '/^CK.TXT/{print $NF}' | sed 's/RIB //')
old=$("$T10" dump -w 34 -n 1 "$T/cks.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}')
"$T10" poke "$T/cks.dsk" "$rb:34" "$(printf '%o' $((0$old ^ 0100000)))" >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/cks.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*carries checksum*}" ]; then
	ok "check catches a wrong retrieval pointer checksum"
else
	no "check catches a wrong retrieval pointer checksum (rc=$rc): $(echo "$out"|grep '^  '|head -2)"
fi

# 74. A name that is already there is refused rather than duplicated, because
#     two entries for one name is exactly the cross-linking `check` exists to
#     find and a writer should not be the thing that makes it.
out=$(tmo 60 "$T10" put -a "$T/wr.dsk" '[1,4]NEW.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*already in the directory*}" ]; then
	ok "put refuses a name that is taken"
else
	no "put refuses a name that is taken (rc=$rc): $out"
fi

# 75. Round trip: the structure a put/del pair leaves behind is the one it
#     started with.  Compared with `verify`, which is content rather than bytes
#     -- the file's old blocks are deliberately NOT erased, so the images differ
#     and the filesystems do not.
"$T10" manifest "$T/ck.dsk" > "$T/wr0.mf" 2>/dev/null
out=$(tmo 60 "$T10" del "$T/wr.dsk" '[1,4]NEW.TXT' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "del removes it"; else no "del removes it (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" verify "$T/wr.dsk" "$T/wr0.mf" 2>&1)
chk "and puts the structure back" "$out" "0 differences"
chk "the SAT is back where it started" \
    "$("$T10" free "$T/wr.dsk" 2>/dev/null | tail -1)" \
    "$("$T10" free "$T/ck.dsk" 2>/dev/null | tail -1)"
out=$(tmo 60 "$T10" check "$T/wr.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and it still checks clean"; else no "and it still checks clean: $out"; fi

# 76. Deleting what is not there, and what must not be deleted.
out=$(tmo 60 "$T10" del "$T/wr.dsk" '[1,4]NOSUCH.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no such file*}" ]; then ok "del names a file that is not there"
else no "del names a file that is not there (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" del "$T/wr.dsk" '[1,4]SUB.SFD' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*is a directory*}" ]; then ok "del refuses a directory"
else no "del refuses a directory (rc=$rc): $out"; fi

# 77. A written file survives repacking, which is the manifest's own property
#     applied to the writer: the words are the file, the bytes are the container.
"$T10" put -a "$T/wr.dsk" '[1,4]NEW.TXT' "$T/host.txt" >/dev/null 2>&1
"$T10" manifest "$T/wr.dsk" > "$T/wr1.mf" 2>/dev/null
"$T10" repack -f -P dbd9 "$T/wr.dsk" "$T/wr.dbd9" >/dev/null 2>&1
out=$(tmo 60 "$T10" verify -p dbd9 "$T/wr.dbd9" "$T/wr1.mf" 2>&1)
chk "a written file survives repacking" "$out" "0 differences"

# 77b. A RIB has to begin a SUPER CLUSTER, because the directory entry that
#      names it is a compressed file pointer and a CUP is a super-cluster index.
#      REFSTR says the same: "TAKE 1 BLOCK AT BEGINNING OF SUPER CLUSTER FOR 1ST
#      RIB".  Dropping the rule is invisible whenever the first free cluster
#      happens to be on a boundary already -- which in this fixture it is -- so
#      the test has to arrange for it NOT to be.  Marking cluster 22 in use
#      leaves 23, an odd cluster, as the first free one; a writer that takes it
#      puts the RIB at block 23 and the entry names block 22.
cp "$T/ck.dsk" "$T/sc.dsk"
"$T10" poke "$T/sc.dsk" 21:0 777777760063 >/dev/null 2>&1
rb=$("$T10" put -a "$T/sc.dsk" '[1,4]SC.TXT' "$T/host.txt" 2>/dev/null | sed 's/.*block //')
chk "a RIB is placed at a super cluster boundary" \
    "$("$T10" cat "$T/sc.dsk" '[1,4]SC.TXT' 2>/dev/null)" "HELLO WRITER"
chk "and the block it went to begins one" "$((rb % 2))" "0"
out=$(tmo 60 "$T10" check "$T/sc.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and that structure checks clean too"
else no "and that structure checks clean too: $(echo "$out" | grep '^  ' | head -2)"; fi

# 78. The writer's own limits, refused by name rather than half-done.  A file
#     that cannot fit is not a partially written file.
dd if=/dev/zero of="$T/big.bin" bs=1024 count=200 2>/dev/null
out=$(tmo 60 "$T10" put "$T/wr.dsk" '[1,4]BIG.BIN' "$T/big.bin" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "a file with no room is refused"
else no "a file with no room is refused (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" check "$T/wr.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a refused put leaves nothing behind"
else no "and a refused put leaves nothing behind: $(echo "$out" | grep '^  ' | head -2)"; fi

# 79. put and get are inverses at the word level, which is the only level at
#     which a PDP-10 file has an identity.
"$T10" get "$T/wr.dsk" '[1,4]HELLO.TXT' "$T/round.bin" >/dev/null 2>&1
out=$(tmo 60 "$T10" put "$T/wr.dsk" '[1,4]ROUND.TXT' "$T/round.bin" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "put takes what get wrote"; else no "put takes what get wrote: $out"; fi
"$T10" get "$T/wr.dsk" '[1,4]ROUND.TXT' "$T/round2.bin" >/dev/null 2>&1
if cmp -s "$T/round.bin" "$T/round2.bin"; then ok "get/put/get is the identity"
else no "get/put/get is the identity"; fi

# ---------------------------------------------------------------------------
# The file commands and the shell.  PLAN.md validates this phase with
# "round-trips compare bytes", so these compare bytes.
# ---------------------------------------------------------------------------

# 80. cp, and the round trip that validates it: the copy is a NEW file -- its
#     own RIBs, its own allocation, its own checksums -- so the thing that has
#     to be identical is the CONTENT, and `get` on both is how you find out.
cp "$T/ck.dsk" "$T/fc.dsk"
out=$(tmo 60 "$T10" cp "$T/fc.dsk" '[1,4]HELLO.TXT' 'COPY.TXT' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "cp copies a file"; else no "cp copies a file (rc=$rc): $out"; fi
"$T10" get "$T/fc.dsk" '[1,4]HELLO.TXT' "$T/o1.bin" >/dev/null 2>&1
"$T10" get "$T/fc.dsk" '[1,4]COPY.TXT'  "$T/o2.bin" >/dev/null 2>&1
if cmp -s "$T/o1.bin" "$T/o2.bin"; then ok "and the copy is byte-identical"
else no "and the copy is byte-identical"; fi
out=$(tmo 60 "$T10" check "$T/fc.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the structure checks clean"
else no "and the structure checks clean: $(echo "$out"|grep '^  '|head -2)"; fi
# A copy is NOT a block-for-block duplicate: it gets its own RIB somewhere else.
r1=$("$T10" ls -l "$T/fc.dsk" '[1,4]' | awk -F'\t' '/^HELLO.TXT/{print $NF}')
r2=$("$T10" ls -l "$T/fc.dsk" '[1,4]' | awk -F'\t' '/^COPY.TXT/{print $NF}')
if [ "$r1" != "$r2" ]; then ok "and it is a new file, not a second name"
else no "and it is a new file, not a second name ($r1 = $r2)"; fi

# 81. mv renames without moving data: same RIB block, same contents.
before=$("$T10" ls -l "$T/fc.dsk" '[1,4]' | awk -F'\t' '/^COPY.TXT/{print $NF}' | sed 's/RIB //')
out=$(tmo 60 "$T10" mv "$T/fc.dsk" '[1,4]COPY.TXT' 'RENAM.BIN' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "mv renames a file"; else no "mv renames a file (rc=$rc): $out"; fi
after=$("$T10" ls -l "$T/fc.dsk" '[1,4]' | awk -F'\t' '/^RENAM.BIN/{print $NF}' | sed 's/RIB //')
chk "and does not move the data" "$after" "$before"
chk "and the old name is gone" "$("$T10" ls "$T/fc.dsk" '[1,4]' | grep -c '^COPY.TXT$')" "0"
"$T10" get "$T/fc.dsk" '[1,4]RENAM.BIN' "$T/o3.bin" >/dev/null 2>&1
if cmp -s "$T/o1.bin" "$T/o3.bin"; then ok "and the contents survive the rename"
else no "and the contents survive the rename"; fi

# 82. BOTH RIBs carry the name.  A rename that changed only the primary leaves
#     the reader's rule for recognising the redundant copy -- name, extension
#     and PPN all matching -- true of one block and false of the other, so the
#     copy starts being read as DATA.  The symptom appears in the file's
#     contents, nowhere near the rename, which is why this is asserted here.
alc=$("$T10" ls -l "$T/fc.dsk" '[1,4]' | awk -F'\t' '/^RENAM.BIN/{print $3}' | sed 's/ blocks//')
chk "the redundant RIB was renamed too" \
    "$("$T10" dump -z -w 2 -n 1 "$T/fc.dsk" "$((after + alc - 1))" 2>/dev/null | awk 'NR==2{print $2}')" \
    "$("$T10" sixbit -e RENAM | awk '{print $1}')"
out=$(tmo 60 "$T10" check "$T/fc.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the structure still checks clean"
else no "and the structure still checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 83. Moving between directories, including into one that is EMPTY.  A UFD is
#     written with slack -- an empty one on the reference pack has RIBSIZ 0 and
#     ten blocks -- so an entry can be made without allocating anything.  Before
#     this, no file could be put into an empty directory, which is most of them.
out=$(tmo 60 "$T10" mv "$T/fc.dsk" '[1,4]RENAM.BIN' '[1,10]OVER.BIN' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "mv moves into an empty directory"
else no "mv moves into an empty directory (rc=$rc): $out"; fi
chk "the file is there" "$("$T10" ls "$T/fc.dsk" '[1,10]' | grep -c '^OVER.BIN$')" "1"
chk "and not here" "$("$T10" ls "$T/fc.dsk" '[1,4]' | grep -c '^RENAM.BIN$')" "0"
"$T10" get "$T/fc.dsk" '[1,10]OVER.BIN' "$T/o4.bin" >/dev/null 2>&1
if cmp -s "$T/o1.bin" "$T/o4.bin"; then ok "and its bytes crossed unchanged"
else no "and its bytes crossed unchanged"; fi
out=$(tmo 60 "$T10" check "$T/fc.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and that checks clean"
else no "and that checks clean: $(echo "$out"|grep '^  '|head -2)"; fi
# RIBPPN follows the file, or the RIB disagrees with the directory holding it.
chk "RIBPPN followed the move" \
    "$("$T10" dump -w 1 -n 1 "$T/fc.dsk" "$after" 2>/dev/null | awk 'NR==2{print $3}')" \
    "000001,,000010"

# 84. Refusals, by name.
out=$(tmo 60 "$T10" cp "$T/fc.dsk" '[1,4]HELLO.TXT' '[1,4]HELLO.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*already in the directory*}" ]; then ok "cp onto itself is refused"
else no "cp onto itself is refused (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" mv "$T/fc.dsk" '[1,4]SUB.SFD' 'X.SFD' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*is a directory*}" ]; then ok "mv refuses a directory"
else no "mv refuses a directory (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" cp "$T/fc.dsk" '[1,4]NOSUCH.TXT' 'X.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no such file*}" ]; then ok "cp names a file that is not there"
else no "cp names a file that is not there (rc=$rc): $out"; fi

# 85. The shell.  Commands come from standard input, so it scripts, which is
#     also what makes it testable at all.
got=$(printf 'cd [1,4]\npwd\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1)
chk "the shell tracks a directory" "$got" "[1,4]"
got=$(printf 'cd [1,4]\ncd SUB\npwd\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1)
chk "and descends into an SFD by name" "$got" "[1,4,SUB]"
got=$(printf 'cd [1,4]\ncd SUB\ncd ..\npwd\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1)
chk "and .. climbs back out" "$got" "[1,4]"
got=$(printf 'cd [1,4]\ntype HELLO.TXT\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1)
chk "and types a file" "$got" "HELLOWORLDAGAINHERE!"
got=$(printf 'cd [1,4]\nls\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1 | tr '\n' ' ')
chk "and lists a directory" "$got" "$("$T10" ls "$T/ck.dsk" '[1,4]' | tr '\n' ' ')"
got=$(printf 'ls\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1 | tr '\n' ' ')
chk "and starts at the MFD" "$got" "$("$T10" ls "$T/ck.dsk" | tr '\n' ' ')"

# 86. READ-ONLY UNLESS -w.  An explorer is what you point at a structure you do
#     not trust, so it must not be able to change one by accident.
cp "$T/ck.dsk" "$T/shro.dsk"
out=$(printf 'cd [1,4]\nrm HELLO.TXT\nquit\n' | tmo 60 "$T10" shell "$T/shro.dsk" 2>&1)
if [ -z "${out##*restart it with -w*}" ]; then ok "the shell refuses to write without -w"
else no "the shell refuses to write without -w: $out"; fi
chk "and the file is still there" \
    "$("$T10" ls "$T/shro.dsk" '[1,4]' | grep -c '^HELLO.TXT$')" "1"
if cmp -s "$T/ck.dsk" "$T/shro.dsk"; then ok "and the image is untouched, byte for byte"
else no "and the image is untouched, byte for byte"; fi

# 87. With -w it goes through the same write.c as everything else, so the same
#     acceptance test applies: the flow ends `check` clean.
cp "$T/ck.dsk" "$T/shrw.dsk"
printf 'cd [1,4]\nmv HELLO.TXT KEPT.TXT\nrm SUB.TXT\nquit\n' | tmo 60 "$T10" shell -w "$T/shrw.dsk" >/dev/null 2>&1
chk "the shell renames with -w" "$("$T10" ls "$T/shrw.dsk" '[1,4]' | grep -c '^KEPT.TXT$')" "1"
chk "and deletes with -w"       "$("$T10" ls "$T/shrw.dsk" '[1,4]' | grep -c '^SUB.TXT$')" "0"
out=$(tmo 60 "$T10" check "$T/shrw.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and what it did checks clean"
else no "and what it did checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 87b. A name already taken at the destination is refused, not overwritten --
#      overwriting would leave the old file's blocks allocated and unreachable.
cp "$T/ck.dsk" "$T/mvo.dsk"
out=$(tmo 60 "$T10" mv "$T/mvo.dsk" '[1,4]HELLO.TXT' 'SUB.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*already in the destination*}" ]; then
	ok "mv onto an existing name is refused"
else
	no "mv onto an existing name is refused (rc=$rc): $out"
fi
chk "and both files are still there" \
    "$("$T10" ls "$T/mvo.dsk" '[1,4]' | grep -c '^HELLO\.TXT$\|^SUB\.TXT$')" "2"

# 87c. A directory with no slack left is GROWN, not refused -- and grown WITHOUT
#      overwriting the entries already there.  [1,10] owns one data block, so
#      filling its 128 words and telling its RIB they are all used leaves nowhere
#      for an entry to go.  This directory does NOT end in its redundant RIB, so
#      it is also the case that caught the first version of the growth path
#      zeroing live entries: the poked words are checked afterwards.
cp "$T/ck.dsk" "$T/full.dsk"
"$T10" poke "$T/full.dsk" 44:5 200 >/dev/null 2>&1            # RIBSIZ = 128 words
# shellcheck disable=SC2046
"$T10" poke "$T/full.dsk" 45:0 $(i=0; while [ $i -lt 128 ]; do printf '1 '; i=$((i+1)); done) >/dev/null 2>&1
out=$(tmo 60 "$T10" put -a "$T/full.dsk" '[1,10]NOROOM.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a directory with no slack is grown"
else no "a directory with no slack is grown (rc=$rc): $out"; fi
chk "and the file it had no room for is in it" \
    "$("$T10" ls "$T/full.dsk" '[1,10]' | grep -c '^NOROOM\.TXT$')" "1"
chk "and the words that were already there are untouched" \
    "$("$T10" dump "$T/full.dsk" 45 | awk '$1==0 || $1==127 {print $2}' | tr '\n' ' ')" \
    "000000000001 000000000001 "
# (No `check` here: this fixture's 128 poked words are 64 fabricated entries
#  pointing nowhere, so the structure is deliberately damaged.  Growth on a real
#  directory is checked in 87e.)

# 87e. GROWTH ON A REAL DIRECTORY, both ways it can happen.  With one block per
#      cluster a UFD starts with a single block of slack -- 64 entries -- so
#      filling it forces growth once per 64 files, and 200 files means growing
#      three times over.  `put` allocates data as it goes, so the cluster after
#      the directory is always taken and every growth here appends a NEW
#      retrieval pointer.  `mv` allocates nothing, so growth after a mv finds the
#      next cluster free and EXTENDS the last pointer instead -- the other branch,
#      and the one that must leave the pointer's checksum alone.
"$T10" mkfs -f -c 1 -b 4000 -s GROW -U GROW0 "$T/grow.dsk" >/dev/null 2>&1
i=1
while [ $i -le 200 ]; do
	"$T10" put -a "$T/grow.dsk" "[1,2]G$i.TXT" "$T/host.txt" >/dev/null 2>&1 || break
	i=$((i + 1))
done
chk "a 3-block UFD takes 200 files" "$i" "201"
chk "and lists all 200" "$("$T10" ls "$T/grow.dsk" '[1,2]' | grep -c '^G')" "200"
out=$(tmo 60 "$T10" check "$T/grow.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a grown UFD checks clean"
else no "and a grown UFD checks clean: $(echo "$out"|grep '^  '|head -2)"; fi
_bad=0
for _n in 1 64 65 128 129 192 200; do
	"$T10" get -a -f "$T/grow.dsk" "[1,2]G$_n.TXT" "$T/grew.txt" >/dev/null 2>&1 &&
		cmp -s "$T/grew.txt" "$T/host.txt" || _bad=$((_bad + 1))
done
chk "and every file across the growth boundaries still reads back" "$_bad" "0"
# The other branch: mv 100 files in from a second UFD, allocating nothing.
i=1
while [ $i -le 100 ]; do
	"$T10" put -a "$T/grow.dsk" "[1,3]M$i.TXT" "$T/host.txt" >/dev/null 2>&1 || break
	"$T10" mv "$T/grow.dsk" "[1,3]M$i.TXT" "[1,2]M$i.TXT" >/dev/null 2>&1 || break
	i=$((i + 1))
done
chk "and 100 more arrive by mv, which allocates nothing" \
    "$("$T10" ls "$T/grow.dsk" '[1,2]' | grep -c '^M')" "100"
out=$(tmo 60 "$T10" check "$T/grow.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and growing by the contiguous branch checks clean"
else no "and growing by the contiguous branch checks clean: $(echo "$out"|grep '^  '|head -2)"; fi
# A directory that grew is still one the monitor's own arithmetic accepts:
# RIBALC must equal the blocks its pointers cover, which `check` verifies, and
# what it lists must survive a round trip through manifest/verify.
"$T10" manifest "$T/grow.dsk" > "$T/grow.man" 2>/dev/null
out=$(tmo 60 "$T10" verify "$T/grow.dsk" "$T/grow.man" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a grown structure verifies against its own manifest"
else no "and a grown structure verifies against its own manifest (rc=$rc): $out"; fi

# 87g. A DIRECTORY'S RIBSIZ IS A WHOLE NUMBER OF BLOCKS, which is what the monitor
#      writes.  Measured, not assumed: every directory on all three sample packs
#      has one -- 48 UFDs and 273 SFDs across two monitor versions, no exception --
#      and the monitor rounded one of THIS writer's directories up when it added an
#      entry of its own.  So RIBSIZ moves a block at a time and the 63 slots after
#      the new entry are zero, which is what an unused slot is.
"$T10" mkfs -f -c 1 -b 4000 -s ROUND -U ROUND0 "$T/round.dsk" >/dev/null 2>&1
_rsz() { "$T10" ls -l "$T/round.dsk" | awk -v p="$1" '$1==p{print $2+0}'; }
chk "a directory mkfs creates is a whole number of blocks" \
    "$("$T10" ls -l "$T/round.dsk" | awk '$NF=="dir"{w=$2+0; if (w % 128) n++} END{print n+0}')" "0"
chk "and the MFD is one block, not the 14 words its entries occupy" "$(_rsz '[1,1]')" "128"
"$T10" put -a "$T/round.dsk" '[1,2]R1.TXT' "$T/host.txt" >/dev/null 2>&1
chk "one file makes a directory one block long" "$(_rsz '[1,2]')" "128"
i=2
while [ $i -le 64 ]; do
	"$T10" put -a "$T/round.dsk" "[1,2]R$i.TXT" "$T/host.txt" >/dev/null 2>&1 || break
	i=$((i + 1))
done
chk "and 64 entries still fit in that one block" "$(_rsz '[1,2]')" "128"
"$T10" put -a "$T/round.dsk" '[1,2]R65.TXT' "$T/host.txt" >/dev/null 2>&1
chk "the 65th takes the next whole block" "$(_rsz '[1,2]')" "256"
chk "and all 65 are listed" "$("$T10" ls "$T/round.dsk" '[1,2]' | grep -c '^R')" "65"
out=$(tmo 60 "$T10" check "$T/round.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a block-rounded directory checks clean"
else no "and a block-rounded directory checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# THE EXPOSED SLOTS MUST BE ZERO, AND A FRESH IMAGE CANNOT SHOW THAT.  Rounding
# brings the whole rest of the block into range as entry slots, so a RECYCLED
# cluster's old contents would be read as entries nobody wrote.  On an image `mkfs`
# just made those words are zero anyway, so the block is DIRTIED first -- which is
# what a cluster handed back and reissued looks like.  At one block per cluster a
# new directory's data block is the one after its RIB, the copy being at the end.
"$T10" mkfs -f -c 1 -b 4000 -s DIRTY -U DIRTY0 "$T/dirty.dsk" >/dev/null 2>&1
_dblk=$(( $("$T10" ls -l "$T/dirty.dsk" | awk '/^\[1,2\]/{print $(NF-1)}') + 1 ))
# shellcheck disable=SC2046
"$T10" poke "$T/dirty.dsk" "$_dblk:0" \
    $(i=0; while [ $i -lt 128 ]; do printf '777777777777 '; i=$((i+1)); done) >/dev/null 2>&1
"$T10" put -a "$T/dirty.dsk" '[1,2]ONE.TXT' "$T/host.txt" >/dev/null 2>&1
chk "a recycled block's 126 leftover words are zeroed by the rounding" \
    "$("$T10" dump -z -w 2 -n 126 "$T/dirty.dsk" "$_dblk" | awk 'NR>1 && $2+0 != 0' | wc -l)" "0"
chk "and the directory lists the one file, not 64 invented ones" \
    "$("$T10" ls "$T/dirty.dsk" '[1,2]' | wc -l)" "1"
out=$(tmo 60 "$T10" check "$T/dirty.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a directory grown over old data checks clean"
else no "and a directory grown over old data checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 87f. GROWTH ON A DISK WITH NO ROOM TO GROW INTO.  Two sequences, and the second
#      is the one worth having: growth allocates BEFORE the file's data does, so a
#      put can leave a directory one cluster bigger and still fail.  Either way the
#      structure has to come out clean -- a refusal that leaks a cluster is how
#      "check is clean" stops meaning anything.
#
#      At one block per cluster a 3-block UFD holds 64 entries and every tiny file
#      costs three clusters, one of data and two of RIB.  SPARE.TXT exists to be
#      deleted later: freeing space in ANOTHER directory is the only way to leave
#      [1,3] full while the disk has room, since deleting from [1,3] itself would
#      hand back an entry slot and growth would never be reached.
"$T10" mkfs -f -c 1 -b 400 -s TIGHT -U TIGHT0 "$T/tight.dsk" >/dev/null 2>&1
i=1
while [ $i -le 64 ]; do
	"$T10" put -a "$T/tight.dsk" "[1,3]T$i.TXT" "$T/host.txt" >/dev/null 2>&1 || break
	i=$((i + 1))
done
"$T10" put -a "$T/tight.dsk" '[1,4]SPARE.TXT' "$T/host.txt" >/dev/null 2>&1
chk "a 3-block UFD at one block per cluster holds exactly 64 entries" \
    "$("$T10" ls "$T/tight.dsk" '[1,3]' | grep -c '^T')" "64"
_free=$("$T10" check "$T/tight.dsk" 2>/dev/null | sed -n 's/.*use, \([0-9]*\) free.*/\1/p')
dd if=/dev/zero of="$T/tight.bin" bs=1024 count="$((${_free:-2} - 2))" 2>/dev/null
"$T10" put "$T/tight.dsk" '[1,4]FILL.DAT' "$T/tight.bin" >/dev/null 2>&1
chk "and a file sized from the SAT, plus its two RIBs, leaves none free" \
    "$("$T10" check "$T/tight.dsk" 2>/dev/null | sed -n 's/.*use, \([0-9]*\) free.*/\1/p')" "0"
out=$(tmo 60 "$T10" put -a "$T/tight.dsk" '[1,3]NOGROW.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no free cluster*}" ]; then
	ok "growth on a full disk is refused by name"
else
	no "growth on a full disk is refused by name (rc=$rc): $out"
fi
out=$(tmo 60 "$T10" check "$T/tight.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and that refusal left the structure clean"
else no "and that refusal left the structure clean: $(echo "$out"|grep '^  '|head -2)"; fi
chk "and the directory is still in its original 3 blocks" \
    "$("$T10" ls -l "$T/tight.dsk" | awk '/^\[1,3\]/{print $4}')" "3"
# Three clusters free, in another directory: growth takes one, the file wants three.
"$T10" del "$T/tight.dsk" '[1,4]SPARE.TXT' >/dev/null 2>&1
out=$(tmo 60 "$T10" put -a "$T/tight.dsk" '[1,3]HALF.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no room for*}" ]; then
	ok "with three clusters free the directory grows but the file still has nowhere to go"
else
	no "expected the file allocation to fail after the growth (rc=$rc): $out"
fi
chk "and the growth that did happen is on the disk" \
    "$("$T10" ls -l "$T/tight.dsk" | awk '/^\[1,3\]/{print $4}')" "4"
out=$(tmo 60 "$T10" check "$T/tight.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a directory grown by a put that then failed is still clean"
else no "and a directory grown by a put that then failed is still clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 87d. cp refuses a file whose RIBSIZ claims more than its pointers cover.
#      Copying what happened to be readable would produce a file that is a
#      different length from the one it claims to be a copy of.
cp "$T/ck.dsk" "$T/trunc.dsk"
"$T10" poke "$T/trunc.dsk" 50:5 2000 >/dev/null 2>&1          # HELLO.TXT's RIBSIZ
out=$(tmo 60 "$T10" cp "$T/trunc.dsk" '[1,4]HELLO.TXT' 'CP.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*truncated*}" ]; then ok "cp refuses a truncated file"
else no "cp refuses a truncated file (rc=$rc): $out"; fi

# 88. An unknown command is an error, not a silent no-op -- a scripted shell
#     that ignores a typo does the wrong thing and says nothing.
out=$(printf 'wibble\nquit\n' | tmo 60 "$T10" shell "$T/ck.dsk" 2>&1)
if [ -z "${out##*no such command*}" ]; then ok "the shell names a command it does not have"
else no "the shell names a command it does not have: $out"; fi

# ---------------------------------------------------------------------------
# The magtape CONTAINER layer.  Framing only: what a record MEANS -- a BACKUP
# saveset, a FAILSAFE tape -- is a format above this and is not interpreted.
# ---------------------------------------------------------------------------

# 89. A .tap file is <4-byte LE length> <data, padded to even> <same length>,
#     with 0 for a tape mark and 0xFFFFFFFF for end of medium.  Built here, byte
#     by byte, so nothing is copied out of anyone's tape.
mktap() {
	# two 10-byte records, a tape mark, then EOM
	{
	  printf '\012\000\000\000'
	  printf '\001\002\003\004\005\006\007\010\011\012'
	  printf '\012\000\000\000'
	  printf '\012\000\000\000'
	  printf '\377\376\375\374\373\372\371\370\367\366'
	  printf '\012\000\000\000'
	  printf '\000\000\000\000'
	  printf '\377\377\377\377'
	} > "$1"
}
mktap "$T/t.tap"
got=$(tmo 30 "$T10" tape "$T/t.tap" 2>&1 | head -1)
chk "the tape framing is read" "$got" "2 records, 1 tape mark, 20 bytes of data"
# 10 bytes is exactly two core words -- five frames per word is the magtape
# convention, which is why `tape` defaults to core and not to le64.
got=$(tmo 30 "$T10" tape "$T/t.tap" 2>&1 | tail -1)
chk "and a record length is reported in words" "$got" "record length 10 = 2 core words"
chk "records are numbered from zero" \
    "$(tmo 30 "$T10" tape -v "$T/t.tap" 2>&1 | sed -n '2p' | tr -s ' ')" " 0 10 bytes"
chk "and a tape mark is one" \
    "$(tmo 30 "$T10" tape -v "$T/t.tap" 2>&1 | grep -c '  tape mark$')" "1"

# 90. The words of a record, through the packing.  01 02 03 04 05 in core is
#     bits 0-7,8-15,16-23,24-31 then the low nibble of the fifth byte, so
#     (1<<28)|(2<<20)|(3<<12)|(4<<4)|5 = 002010030105.  Worked out from the
#     packing rather than read off the tool.
got=$(tmo 30 "$T10" tape -r 0 "$T/t.tap" 2>&1 | sed -n '2p' | awk '{print $2}')
chk "a record decodes to words" "$got" "002010030105"
chk "and a record has the right number of them" \
    "$(tmo 30 "$T10" tape -r 0 "$T/t.tap" 2>&1 | grep -c '^ ')" "2"
got=$(tmo 30 "$T10" tape -r 2 "$T/t.tap" 2>&1)
chk "and a tape mark says so" "$got" "record 2 is a tape mark"

# 90b. An ODD-length record is padded to an even boundary, and the pad is
#      counted by neither length.  A reader that does not skip it reads the pad
#      byte as the start of the trailing length and every record after it is
#      misframed -- so this needs a tape that actually has one.
{
  printf '\012\000\000\000'
  printf '\001\002\003\004\005\006\007\010\011\012'
  printf '\012\000\000\000'
  printf '\005\000\000\000'
  printf '\101\102\103\104\105'
  printf '\000'
  printf '\005\000\000\000'
  printf '\012\000\000\000'
  printf '\013\014\015\016\017\020\021\022\023\024'
  printf '\012\000\000\000'
  printf '\000\000\000\000'
  printf '\377\377\377\377'
} > "$T/odd.tap"
got=$(tmo 30 "$T10" tape "$T/odd.tap" 2>&1 | head -1)
chk "an odd-length record is padded, not miscounted" "$got" \
    "3 records, 1 tape mark, 25 bytes of data"
chk "and the records after it still frame" \
    "$(tmo 30 "$T10" tape -v "$T/odd.tap" 2>&1 | grep -c 'bytes$')" "3"

# 91. The trailing length is what lets a tape be read backwards, so a
#     disagreement is the one structural error a container reader can find on
#     its own.  It is reported rather than passed over.
mktap "$T/bad.tap"
printf '\013\000\000\000' | dd of="$T/bad.tap" bs=1 seek=14 conv=notrunc 2>/dev/null
out=$(tmo 30 "$T10" tape "$T/bad.tap" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*disagree*}" ]; then ok "a length disagreement is reported"
else no "a length disagreement is reported (rc=$rc): $out"; fi

# 92. A record that is not a whole number of groups cannot be words, and saying
#     so beats printing a word that is part of the next one.
out=$(tmo 30 "$T10" tape -p le64 -r 0 "$T/t.tap" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*not a whole number*}" ]; then
	ok "a record that does not divide by the packing is refused"
else
	no "a record that does not divide by the packing is refused (rc=$rc): $out"
fi
out=$(tmo 30 "$T10" tape -r 99 "$T/t.tap" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*there is no record 99*}" ]; then ok "a record past the end is named"
else no "a record past the end is named (rc=$rc): $out"; fi

# 93. -o writes the record's words back out in the same packing, so a record
#     round-trips through the tool byte for byte.
"$T10" tape -r 0 -o "$T/rec0.bin" "$T/t.tap" >/dev/null 2>&1
dd if="$T/t.tap" of="$T/rec0.want" bs=1 skip=4 count=10 2>/dev/null
if cmp -s "$T/rec0.bin" "$T/rec0.want"; then ok "a record extracts byte-identically"
else no "a record extracts byte-identically"; fi

# ---------------------------------------------------------------------------
# BACKUP save sets: the ARCHIVE layer over the tape container.
# ---------------------------------------------------------------------------

# 94. A save set, built here word by word from the format BACKUP documents in
#     its own source.  A record is a 32-word header and a 512-word data page;
#     the data page holds G$LND words of overhead blocks and then G$SIZ words of
#     the file.  Nothing is copied from anyone's tape.
w5() {  # one word, core packing: bits 0-7,8-15,16-23,24-31, low nibble of the 5th
	_v=$1
	printf "\\$(printf '%03o' $(( (_v >> 28) & 255 )))\\$(printf '%03o' $(( (_v >> 20) & 255 )))\\$(printf '%03o' $(( (_v >> 12) & 255 )))\\$(printf '%03o' $(( (_v >> 4) & 255 )))\\$(printf '%03o' $(( _v & 15 )))"
}
zw() { dd if=/dev/zero bs=5 count=$1 2>/dev/null; }   # N zero words
aw() { printf '%d' "0$("$T10" sixbit -a -e "$1" | awk '{print $1}')"; }  # ASCII7 word

GF_EOF=34359738368     # 1B0 = 2^35
GF_NCH=8589934592      # 1B2 = 2^33
GF_SOF=4294967296      # 1B3 = 2^32

mksaveset() {
	{
	  # ---- record 0: T$BEG, with a 4-word O$SYSN overhead block ----
	  printf '\240\012\000\000'                  # SIMH length: 2720 bytes
	  w5 2; w5 1; w5 1; w5 $GF_NCH; w5 0; w5 0; w5 4
	  zw 25                                      # rest of the 32-word header
	  w5 $(( (4 << 18) | 4 )); zw 3              # O$SYSN, 4 words
	  zw 508
	  printf '\240\012\000\000'
	  # ---- record 1: T$FIL, one file, all of it ----
	  printf '\240\012\000\000'
	  w5 4; w5 2; w5 1; w5 $(( GF_SOF | GF_EOF | GF_NCH )); w5 0; w5 2; w5 7
	  zw 25
	  w5 $(( (1 << 18) | 7 ))                    # O$NAME, 7 words
	  w5 $(( (1 << 18) | 2 )); w5 $(aw DSK)      #   1 = DEVICE
	  w5 $(( (2 << 18) | 2 )); w5 $(aw HELLO)    #   2 = NAME
	  w5 $(( (3 << 18) | 2 )); w5 $(aw TXT)      #   3 = EXTENSION
	  w5 $(aw ABCDE); w5 $(aw FGHIJ)             # two words of file data
	  zw 503
	  printf '\240\012\000\000'
	  printf '\000\000\000\000'                  # tape mark
	  printf '\377\377\377\377'                  # end of medium
	} > "$1"
}
mksaveset "$T/ss.tap"
chk "the container sees six-hundred-odd words" \
    "$(tmo 30 "$T10" tape "$T/ss.tap" 2>&1 | tail -1)" "record length 2720 = 544 core words"

got=$(tmo 30 "$T10" saveset "$T/ss.tap" 2>&1)
chk "the save set lists its file" "$(echo "$got" | head -1 | tr -s ' ')" "DSK:HELLO.TXT 2 words"
chk "and counts it" "$(echo "$got" | tail -1)" "1 file in 1 save set"
chk "record types are named" \
    "$(tmo 30 "$T10" saveset -v "$T/ss.tap" 2>&1 | grep -c 'save start\|file data')" "2"

# 95. The file comes back out.  -a is the 7-bit ASCII reading, which is what
#     makes this comparable with what went in.
rm -rf "$T/ssx" && mkdir -p "$T/ssx"
tmo 30 "$T10" saveset -a -x "$T/ssx" "$T/ss.tap" >/dev/null 2>&1
chk "a saved file extracts" "$(cat "$T/ssx/DSK_HELLO.TXT" 2>/dev/null)" "ABCDEFGHIJ"

# 96. The record checksum, BACKRS.MAC's CHKSUM: a 36-bit add and a 36-bit LEFT
#     ROTATE by one, per word, over all 544, with the stored word zero while it
#     is computed.  A record that says GF$NCH has none, and every record of the
#     sample tape says so -- which is why they all carry zero.  Clear that bit
#     and the checksum is suddenly claimed, and wrong.
cp "$T/ss.tap" "$T/ssck.tap"
printf '\000\000\000\000\000' | dd of="$T/ssck.tap" bs=1 seek=19 conv=notrunc 2>/dev/null
out=$(tmo 30 "$T10" saveset "$T/ssck.tap" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*checksum*}" ]; then ok "a claimed checksum is checked"
else no "a claimed checksum is checked (rc=$rc): $out"; fi

# 96b. ...and a CORRECT one passes.  Without this the checksum tests prove only
#      that a wrong value is noticed, which any broken arithmetic also achieves:
#      both "do not rotate" and "sum the stored word in too" survived until
#      there was a record whose checksum they had to be able to REPRODUCE.
#      374275122510 is CHKSUM run over this exact record by hand -- add and
#      rotate left one, 544 times, with G$CHK zero throughout.
{
  printf '\240\012\000\000'
  w5 2; w5 1; w5 1; w5 $GF_NCH; w5 0; w5 0; w5 4
  zw 25
  w5 $(( (4 << 18) | 4 )); zw 3
  zw 508
  printf '\240\012\000\000'
  printf '\240\012\000\000'
  w5 4; w5 2; w5 1; w5 $(( GF_SOF | GF_EOF )); w5 33872454984; w5 2; w5 7
  zw 25
  w5 $(( (1 << 18) | 7 ))
  w5 $(( (1 << 18) | 2 )); w5 $(aw DSK)
  w5 $(( (2 << 18) | 2 )); w5 $(aw HELLO)
  w5 $(( (3 << 18) | 2 )); w5 $(aw TXT)
  w5 $(aw ABCDE); w5 $(aw FGHIJ)
  zw 503
  printf '\240\012\000\000'
  printf '\000\000\000\000'
  printf '\377\377\377\377'
} > "$T/ssok.tap"
out=$(tmo 30 "$T10" saveset "$T/ssok.tap" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ -n "${out##*checksum*}" ]; then
	ok "a correct checksum is reproduced"
else
	no "a correct checksum is reproduced (rc=$rc): $out"
fi

# 97. Records that are not BACKUP records are said to be so, rather than having
#     a header read out of whatever happened to be there.
out=$(tmo 30 "$T10" saveset "$T/t.tap" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*not the*}" ]; then
	ok "a tape that is not a save set is refused"
else
	no "a tape that is not a save set is refused (rc=$rc): $out"
fi

# ---------------------------------------------------------------------------
# Writing a save set.  There is ONE transcription of the format (backup.h), so
# the reader and the writer cannot drift apart about what a record is -- which
# is why the round trip below is a weaker test than it looks, and why the
# checksum and the record LAYOUT are asserted separately.
# ---------------------------------------------------------------------------

# 98. Files off a structure, onto a tape, and back.
"$T10" save "$T/ck.dsk" "$T/out.tap" '[1,4]HELLO.TXT' '[1,4]SUB.TXT' >/dev/null 2>&1
chk "a written tape has the records it should" \
    "$(tmo 30 "$T10" tape "$T/out.tap" 2>&1 | head -1)" \
    "4 records, 1 tape mark, 10880 bytes of data"
got=$(tmo 30 "$T10" saveset "$T/out.tap" 2>&1)
chk "and our own reader lists both files" "$(echo "$got" | tail -1)" "2 files in 1 save set"
chk "with the names they had" \
    "$(echo "$got" | grep '^DSK:' | awk '{print $1}' | tr '\n' ' ')" \
    "DSK:[1,4]HELLO.TXT DSK:[1,4]SUB.TXT "

rm -rf "$T/tx" && mkdir -p "$T/tx"
tmo 30 "$T10" saveset -x "$T/tx" "$T/out.tap" >/dev/null 2>&1
"$T10" get -f -P core "$T/ck.dsk" '[1,4]HELLO.TXT' "$T/tx/want" >/dev/null 2>&1
if cmp -s "$T/tx/DSK_1_4_HELLO.TXT" "$T/tx/want"; then ok "and a file comes back byte-identical"
else no "and a file comes back byte-identical"; fi

# 99. The checksums are COMPUTED, not suppressed.  BACKUP's own sample tape sets
#     GF$NCH on every record -- the format saying "there is nothing to check" --
#     which is a legitimate thing to write and a poor thing to write once CHKSUM
#     is implemented.  So: no record may claim GF$NCH, and every one must verify.
chk "no written record claims GF\$NCH" \
    "$(tmo 30 "$T10" saveset -v "$T/out.tap" 2>&1 | grep -c 'flag 0*1[04]0000000000')" "0"
out=$(tmo 30 "$T10" saveset "$T/out.tap" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ -n "${out##*checksum*}" ]; then ok "and every one of them verifies"
else no "and every one of them verifies (rc=$rc): $out"; fi

# 100. A$FHLN IS ZERO, and that is not laziness.  On a restore BACKRS.MAC reads
#      it and asks `CAIGE T1,LN$AFH ;IS THIS TAPE THE OLD FORMAT?`, with LN$AFH
#      = 36 octal = 30.  Thirty or more means "read the extended attributes",
#      and a new-format O$FILE in that same source is 200 OCTAL words -- not the
#      31 written here.  Putting the true header length in a 31-word block
#      invites BACKUP to read attributes out of a block that has none.  Zero
#      takes the old-format path, which is the path the sample tape takes.
chk "A\$FHLN is zero, so BACKUP takes the old-format path" \
    "$(tmo 30 "$T10" tape -r 1 "$T/out.tap" 2>/dev/null | awk '$1==43{print $2}')" \
    "000000000000"

# 100b. GF$SOF and GF$EOF are written on the records that start and end a file.
#       Our own reader does not NEED GF$EOF -- it closes a file when the next
#       one's name turns up -- so removing it changes nothing this suite would
#       otherwise notice, and a mutant that dropped it survived.  BACKUP needs
#       it.  Assert the bits, not their effect on us.  HELLO.TXT fits in one
#       record, so that record is both the first and the last of its file:
#       GF$EOF (1B0 = 400000000000) plus GF$SOF (1B3 = 40000000000).
chk "a one-record file is flagged both first and last" \
    "$(tmo 30 "$T10" tape -r 1 "$T/out.tap" 2>/dev/null | awk '$1==3{print $2}')" \
    "440000000000"

# 101. The overhead area is O\$NAME then O\$FILE, and G\$LND counts both.  A
#      reader that trusted G\$SIZ alone would read the name as file data.
chk "G\$LND counts the whole overhead area" \
    "$(tmo 30 "$T10" saveset -v "$T/out.tap" 2>&1 | awk 'NR==2{print $NF}')" "overhead"

# 102. Refusals.
out=$(tmo 30 "$T10" save "$T/ck.dsk" "$T/x.tap" '[1,4]SUB.SFD' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*is a directory*}" ]; then ok "save refuses a directory"
else no "save refuses a directory (rc=$rc): $out"; fi
out=$(tmo 30 "$T10" save "$T/ck.dsk" "$T/x.tap" '[1,4]NOSUCH.TXT' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*no such file*}" ]; then ok "save names a file that is not there"
else no "save names a file that is not there (rc=$rc): $out"; fi

# ---------------------------------------------------------------------------
# The creation date and protection a written file carries.
# ---------------------------------------------------------------------------

# 103. TOPS-10's 15-bit date, CLOCK1.MAC's THSDA:
#        THSDAT = ((year-1964)*12 + month)*31 + day - 32
#      Every month is 31 days long whether it is or not, which is what makes it
#      reversible without a calendar.  A file written now must decode back to
#      today -- computed here from `date`, not from the tool.
cp "$T/ck.dsk" "$T/dt.dsk"
printf 'DATED\n' > "$T/dated.txt"
"$T10" put -a "$T/dt.dsk" '[1,4]DATED.TXT' "$T/dated.txt" >/dev/null 2>&1
rb=$("$T10" ls -l "$T/dt.dsk" '[1,4]' | awk -F'\t' '/^DATED.TXT/{print $NF}' | sed 's/RIB //')
extrh=$("$T10" dump -w 3 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $3}' | sed 's/.*,,//')
prv=$("$T10" dump -w 4 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}')
# the date this suite is being run on, through the same formula
want=$(( ( ( ($(date +%Y) - 1964) * 12 + $(date +%-m) ) * 31 ) + $(date +%-d) - 32 ))
got=$(( ( (0$extrh >> 15) << 12 ) | (0$extrh & 07777) ))
chk "a written file carries today's date" "$got" "$want"
chk "and the low twelve bits of it are in RIBPRV too" \
    "$(( 0$prv & 07777 ))" "$(( want & 07777 ))"
chk "and a protection of 057, not 000" "$(( 0$prv >> 27 ))" "47"
# 104a. AND THE CALLER CAN CHOOSE IT.  057 is PRVFIL, "owner everything, project
#       read, world NOTHING", which is right for a user's own file and wrong for
#       anything in SYS:.  A TOPS-10 job runs as [2,5]; against [1,4] neither
#       its project nor its programmer number matches, so 057 gives it the third
#       field, 7, PR.NAF, no access -- and the monitor answers `?Lookup error 2`
#       and stops.  281 of the 295 files in [1,4] on the reference pack carry
#       055, readable by everyone.  This is why `-m` exists.
# On a structure of its own: the 64-block fixture has ten free clusters and by
# here they are nearly gone, and "no room" is not what this is testing.
"$T10" mkfs -f -b 2000 -s PROT -U PROT0 "$T/prot.dsk" >/dev/null 2>&1
"$T10" mkdir "$T/prot.dsk" '[1,4]' >/dev/null 2>&1
"$T10" put -a -m 055 "$T/prot.dsk" '[1,4]OPEN.TXT' "$T/host.txt" >/dev/null 2>&1
orb=$("$T10" ls -l "$T/prot.dsk" '[1,4]' | grep '^OPEN\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
chk "put -m sets the protection" \
    "$("$T10" dump -z -w 4 -n 1 "$T/prot.dsk" "$orb" | awk 'NR==2{print $2}' | cut -c1-3)" "055"
# cp is not the place to decide a copy should be more or less reachable than the
# file it came from.
"$T10" cp "$T/prot.dsk" '[1,4]OPEN.TXT' '[1,4]OPEN2.TXT' >/dev/null 2>&1
crb=$("$T10" ls -l "$T/prot.dsk" '[1,4]' | grep '^OPEN2\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
chk "and cp keeps the protection the original had" \
    "$("$T10" dump -z -w 4 -n 1 "$T/prot.dsk" "$crb" | awk 'NR==2{print $2}' | cut -c1-3)" "055"
out=$(tmo 60 "$T10" put -a -m 999 "$T/prot.dsk" '[1,4]BAD.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*three octal digits*}" ]; then ok "and a non-octal -m is refused"
else no "and a non-octal -m is refused (rc=$rc): $out"; fi
# The high three bits of the date are stored TWICE -- as part of the 15-bit
# value at bits 21-35 and again at 18-20 -- because RIBSET stores them twice
# and a real RIB has them duplicated.
chk "the high three date bits are duplicated, as a real RIB has them" \
    "$(( (0$extrh >> 15) & 7 ))" "$(( (0$extrh >> 12) & 7 ))"

# 103b. RIBAUT and RIBTIM, the other two fields the monitor fills in.  RIBTIM is
#       the "new date format": days since 17 November 1858 in the left half and
#       the fraction of the day in the right, in GMT.  The Unix epoch is day
#       40587 of that count, which is the whole of the conversion -- computed
#       here from `date`, not from the tool.
chk "RIBAUT is the directory the file went into" \
    "$("$T10" dump -z -w 22 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $3}')" \
    "000001,,000004"
tim=$("$T10" dump -z -w 29 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}')
chk "RIBTIM is today, counted from 17 November 1858" \
    "$(( 0$tim >> 18 ))" "$(( $(date -u +%s) / 86400 + 40587 ))"

# 103c. And two that are left zero ON PURPOSE, asserted so that nobody fills
#       them in later without meaning to.
#         RIBUNI  "(PRIV'D) UNITS WHICH WROTE FILE" -- its low fifteen bits are
#                 an APR SERIAL NUMBER, the serial of the processor that wrote
#                 the file.  There is no processor here.
#      (RIBEST used to be on this list, on the grounds that nothing here guessed
#      a size.  That was honest and wrong: the monitor READS it, and a file
#      written with a zero there is one it will not run.  It carries the length
#      in blocks now, which is what the monitor's own copy of the same file
#      carries -- see below.)
chk "RIBUNI is left zero when no -S names a processor" \
    "$("$T10" dump -z -w 11 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}')" \
    "000000000000"
# RIBEST is the length in BLOCKS.  DATED.TXT is one block, and the monitor's own
# INITIA.EXE -- 6656 words, 52 blocks -- carries 64 octal, which is 52.
chk "RIBEST carries the length in blocks" \
    "$(( 0$("$T10" dump -z -w 8 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $2}') ))" \
    "1"

# 104. A rename must not lose the date: RIBEXT's left half is the extension and
#      its right half is the date, and rewriting the word wholesale would blank
#      one while setting the other.
before=$("$T10" dump -w 3 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $3}' | sed 's/.*,,//')
"$T10" mv "$T/dt.dsk" '[1,4]DATED.TXT' 'REDATE.TXT' >/dev/null 2>&1
after=$("$T10" dump -w 3 -n 1 "$T/dt.dsk" "$rb" 2>/dev/null | awk 'NR==2{print $3}' | sed 's/.*,,//')
chk "a rename keeps the date" "$after" "$before"
out=$(tmo 60 "$T10" check "$T/dt.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the structure still checks clean"
else no "and the structure still checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# ---------------------------------------------------------------------------
# Making directories.  A DIRECTORY IS A FILE WITH RIPDIR SET -- there is no
# separate creation path, and an empty one is a file of no words, which is
# exactly what an empty UFD on a real pack is: RIBSIZ 0 with two RIBs and some
# slack behind it.
# ---------------------------------------------------------------------------

# 105. A UFD, in the MFD.
cp "$T/ck.dsk" "$T/mk.dsk"
# The fixture is a 64-block disk with ten free clusters, and a directory costs
# three of them: one data block to hold entries, plus its two RIBs.  Free two
# files' worth first so the sequence below fits -- two directories and two files
# is twelve clusters, and the free space is fragmented.  That is the fixture
# being small, not a limit of mkdir.
"$T10" del "$T/mk.dsk" '[1,4]HELLO.TXT' >/dev/null 2>&1
"$T10" del "$T/mk.dsk" '[1,4]SUB.TXT'   >/dev/null 2>&1
out=$(tmo 60 "$T10" mkdir "$T/mk.dsk" '[27,100]' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "mkdir makes a UFD"; else no "mkdir makes a UFD (rc=$rc): $out"; fi
chk "and the MFD lists it" "$("$T10" ls "$T/mk.dsk" | grep -c '^\[27,100\]$')" "1"
out=$(tmo 60 "$T10" check "$T/mk.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the structure checks clean"
else no "and the structure checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 106. It is a directory because RIPDIR says so, not because of its name -- the
#      checker tests the bit and so does the reader, and a UFD that lacked it
#      would list as a file with a curious name.
mrb=$("$T10" ls -l "$T/mk.dsk" | grep '^\[27,100\]' | sed 's/.*RIB //' | awk '{print $1}')
chk "RIPDIR is set in its RIB" \
    "$(( 0$("$T10" dump -z -w 15 -n 1 "$T/mk.dsk" "$mrb" | awk 'NR==2{print $2}') & 0400000 ))" \
    "131072"
# A UFD is entered under its PPN and its RIB calls itself by that PPN too, with
# SIXBIT UFD for an extension.  Getting either wrong makes a directory that one
# of the two readers finds and the other does not.
chk "its RIB names itself by PPN" \
    "$("$T10" dump -z -w 2 -n 1 "$T/mk.dsk" "$mrb" | awk 'NR==2{print $3}')" "000027,,000100"
chk "and calls itself a UFD" \
    "$("$T10" dump -z -w 3 -n 1 "$T/mk.dsk" "$mrb" | awk 'NR==2{print $3}' | sed 's/,,.*//')" \
    "654644"

# 106a. A DIRECTORY IS NOT PROTECTED LIKE A FILE, and the nine bits do not even
#       mean the same kind of thing.  In a data file they are three access
#       LEVELS (PRVFIL, 057: owner everything, project read, world nothing).  In
#       a directory they are three sets of three INDEPENDENT capability bits --
#       RIRXLK lookup, RIRXCR create, RIRXRD read-as-data -- so PRVUFD is 775.
#       This wrote 057 into UFDs, which reads as "anyone whose programmer number
#       matches may not look a file up in here".  Same bits, different meaning,
#       no error message; every UFD on the reference pack carries 775.
chk "a UFD gets PRVUFD, not the file default" \
    "$("$T10" dump -z -w 4 -n 1 "$T/mk.dsk" "$mrb" | awk 'NR==2{print $2}' | cut -c1-3)" "775"

# 106b. RIPNCK -- COMMOD.MAC's own name for RIPDIR!RIPABC, with the comment
#       "DIRECTORIES HAVE BAD CHECKSUMS".  A retrieval pointer's checksum covers
#       the first word the pointer reaches, and the monitor rewrites directory
#       blocks in place without going back to fix it.  Leaving RIPABC clear asks
#       the monitor to check a number nothing keeps true.
chk "and RIPABC with it: a directory's checksums go stale by design" \
    "$("$T10" dump -z -w 15 -n 1 "$T/mk.dsk" "$mrb" | awk 'NR==2{print $3}')" "000000,,420000"

# 106c. RIBQTF and RIBQTO are "(UFD ONLY)" -- logged-in and logged-out quotas in
#       blocks.  Zero is not "unset", it is a quota of no blocks.  Every UFD on
#       the reference pack carries the largest positive 36-bit number in both.
chk "a UFD gets the unlimited quota in both words" \
    "$("$T10" dump -z -w 18 -n 2 "$T/mk.dsk" "$mrb" | awk 'NR>1{print $2}' | tr '\n' ' ')" \
    "377777777777 377777777777 "

# 107. And it can immediately receive a file, which is the point.  The slack a
#      new directory is born with is what dir_extend hands entry slots out of;
#      before that existed, an empty directory could never be written into.
_mkb4=$("$T10" ls -l "$T/mk.dsk" | awk '/^\[27,100\]/{print $4}')
out=$(tmo 60 "$T10" put -a "$T/mk.dsk" '[27,100]NEW.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a new UFD can receive a file"
else no "a new UFD can receive a file (rc=$rc): $out"; fi
chk "and the file reads back" "$("$T10" cat "$T/mk.dsk" '[27,100]NEW.TXT' 2>/dev/null)" "HELLO WRITER"
#      AND IT HAD THE ROOM ALREADY.  Directory growth hides a missing floor: a
#      directory born with no slack would simply be GROWN by the first put, which
#      reads as success and leaves the newborn-slack rule untested.  So the block
#      count is compared across the put -- it must not move.
chk "and the room was already there -- the first file did not grow it" \
    "$("$T10" ls -l "$T/mk.dsk" | awk '/^\[27,100\]/{print $4}')" "$_mkb4"

# 108. An SFD, and a file inside it.  On its own copy and inside the UFD the
#      fixture already has: two directories and two files is twelve clusters on
#      a disk with ten free, and this is about SFDs rather than about arithmetic.
cp "$T/ck.dsk" "$T/mk2.dsk"
"$T10" del "$T/mk2.dsk" '[1,4]HELLO.TXT' >/dev/null 2>&1
out=$(tmo 60 "$T10" mkdir "$T/mk2.dsk" '[1,4,NEWSUB]' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "mkdir makes an SFD"; else no "mkdir makes an SFD (rc=$rc): $out"; fi
chk "the parent lists it as NEWSUB.SFD" \
    "$("$T10" ls "$T/mk2.dsk" '[1,4]' | grep -c '^NEWSUB\.SFD$')" "1"
out=$(tmo 60 "$T10" put -a "$T/mk2.dsk" '[1,4,NEWSUB]INNER.TXT' "$T/host.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a file goes into the SFD"
else no "and a file goes into the SFD (rc=$rc): $out"; fi
chk "and reads back" "$("$T10" cat "$T/mk2.dsk" '[1,4,NEWSUB]INNER.TXT' 2>/dev/null)" "HELLO WRITER"
out=$(tmo 60 "$T10" check "$T/mk2.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and all of that checks clean"
else no "and all of that checks clean: $(echo "$out"|grep '^  '|head -3)"; fi
# An SFD is entered under its SIXBIT name with SIXBIT SFD, not under a PPN.
srb=$("$T10" ls -l "$T/mk2.dsk" '[1,4]' | grep '^NEWSUB\.SFD' | sed 's/.*RIB //' | awk '{print $1}')
chk "the SFD's RIB names itself in SIXBIT" \
    "$("$T10" dump -z -w 2 -n 1 "$T/mk2.dsk" "$srb" | awk 'NR==2{print $2}')" \
    "$("$T10" sixbit -e NEWSUB | awk '{print $1}')"
chk "and its RIBPPN is the UFD it lives in" \
    "$("$T10" dump -z -w 1 -n 1 "$T/mk2.dsk" "$srb" | awk 'NR==2{print $3}')" "000001,,000004"
# An SFD is a directory, so it gets the directory protection and RIPABC -- but
# NOT a quota.  The source says "(UFD ONLY)" and the reference pack agrees:
# every SFD on it carries zero in both words.  RIBPPN is the only thing that
# separates the two cases, which is why the writer tests it.
chk "the SFD is protected as a directory too" \
    "$("$T10" dump -z -w 4 -n 1 "$T/mk2.dsk" "$srb" | awk 'NR==2{print $2}' | cut -c1-3)" "775"
chk "and has no quota, because only a UFD has one" \
    "$("$T10" dump -z -w 18 -n 2 "$T/mk2.dsk" "$srb" | awk 'NR>1{print $2}' | tr '\n' ' ')" \
    "000000000000 000000000000 "

# 109. Refusals.
out=$(tmo 60 "$T10" mkdir "$T/mk.dsk" '[27,100]' 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*already in the directory*}" ]; then
	ok "mkdir refuses a directory that exists"
else
	no "mkdir refuses a directory that exists (rc=$rc): $out"
fi
out=$(tmo 60 "$T10" mkdir "$T/mk.dsk" 'NOTADIR' 2>&1); rc=$?
if [ $rc -ne 0 ]; then ok "mkdir refuses something that is not a directory spec"
else no "mkdir refuses something that is not a directory spec"; fi

# ---------------------------------------------------------------------------
# A structure whose CLUSTER IS MORE THAN ONE BLOCK, which every real pack is
# and which this suite has never had.
# ---------------------------------------------------------------------------

# 110. Why this fixture exists.  Everything above uses one block per cluster, so
#      a file's allocation is exactly the blocks it needs and there is never a
#      spare one.  On a real pack a cluster is ten blocks, so a one-block file
#      owns eight blocks it never fills -- and those blocks keep whatever was on
#      the disk before.  This reader cannot see them: it stops at RIBSIZ.
#      TOPS-10 can, and did: a directory made without clearing them listed
#      correctly under DIRECT and was then followed by a screen of
#      "%WLDLKE RIB or directory read error", the monitor reading old account
#      strings as file names.  A bpc-of-one fixture can never catch that.
#
#      Two blocks per cluster, four per super cluster, 64 blocks, 32 clusters.
mkstrc() {
	img=$1
	mkimg "$img" 64
	for b in 1 10; do
	  "$T10" poke "$img" "$b:0" sixbit:HOM sixbit:DSKC0 0 0 sixbit:CLU >/dev/null 2>&1
	  "$T10" poke "$img" "$b:10" 1,,12 >/dev/null 2>&1          # HOMHOM 1 and 10
	  "$T10" poke "$img" "$b:12" 4 20 >/dev/null 2>&1           # HOMBSC=4 HOMSCU=16
	  "$T10" poke "$img" "$b:14" 301400,,3 171100,,3 1700,,3 2 >/dev/null 2>&1  # HOMBPC=2
	  "$T10" poke "$img" "$b:25" 1 >/dev/null 2>&1              # HOMSPU
	  "$T10" poke "$img" "$b:28" 24 >/dev/null 2>&1             # HOMSAT  block 20
	  "$T10" poke "$img" "$b:38" 40 >/dev/null 2>&1             # HOMMFD  block 32
	  "$T10" poke "$img" "$b:39" 100000020 >/dev/null 2>&1      # HOMPT1  cluster 16
	done
	"$T10" poke "$img" 1:126 707070 1 >/dev/null 2>&1
	"$T10" poke "$img" 10:126 707070 12 >/dev/null 2>&1
	mkbat "$img" 2
	mkbat "$img" 11
	# SAT.SYS: RIB at 20 (cluster 10), its SAT block at 22 (cluster 11)
	mkrib "$img" 20 1,,4 sixbit:SAT 634163,,0 1 4 0 400000 100000012 100000013
	"$T10" poke "$img" 22:0 410303140000 >/dev/null 2>&1   # clusters 0,5,10,11,16,17,20,21
	# MFD: RIB at 32 (cluster 16), entries in block 33
	mkrib "$img" 32 1,,1 1,,1 654644,,0 4 4 400000 400000 200000020
	"$T10" poke "$img" 33:0 1,,1 654644,,10 1,,4 654644,,12 >/dev/null 2>&1
	# [1,4]: RIB at 40 (cluster 20), empty
	mkrib "$img" 40 1,,1 1,,4 654644,,0 0 4 400000 400000 200000024
}
mkstrc "$T/clu.dsk"
out=$(tmo 30 "$T10" check "$T/clu.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a two-block-cluster structure checks clean"
else no "a two-block-cluster structure checks clean: $(echo "$out"|grep '^  '|head -3)"; fi
chk "and its geometry reads back" \
    "$(tmo 30 "$T10" check "$T/clu.dsk" 2>&1 | grep -c '2 blocks per cluster')" "1"
chk "and the MFD lists its directory" "$("$T10" ls "$T/clu.dsk" | tr '\n' ' ')" "[1,1] [1,4] "

# 110b. ONLY THE FIRST EXTENT HAS TO BEGIN A SUPER CLUSTER.  A directory entry
#       names a RIB by a compressed file pointer and a CUP is a super-cluster
#       index, so the extent carrying the RIB must start on one; the rest are
#       free of that, and requiring it of them would refuse files that fit.
#
#       This is only observable where a super cluster is more than a cluster --
#       mkfs makes them equal, so every cluster is aligned there and the
#       distinction cannot be seen.  Here bsc is 4 and bpc is 2, so a super
#       cluster is two clusters and only EVEN clusters begin one.  The SAT is
#       poked to leave exactly clusters 2-3, 7-9 and 13 free: six clusters, in
#       runs beginning 2 (even), 7 (ODD) and 13 (ODD).  A file needing all six
#       can only be placed if the second and third extents may start odd.
#       (All six are clusters this fixture really does leave free.  An earlier
#       version of this test freed cluster 5, which holds the redundant HOM
#       block, and the file landed on top of it -- which `check` said.)
cp "$T/clu.dsk" "$T/odd.dsk"
"$T10" poke "$T/odd.dsk" 22:0 634357777760 >/dev/null 2>&1
: > "$T/odd.txt"
i=0
while [ $i -lt 100 ]; do
	printf 'ODD EXTENT LINE %04d OF A FILE THAT NEEDS ALL THE FREE SPACE.\n' $i >> "$T/odd.txt"
	i=$((i + 1))
done
out=$(tmo 60 "$T10" put -a "$T/odd.dsk" '[1,4]ODD.TXT' "$T/odd.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a file is placed in extents that do not all start a super cluster"
else no "a file is placed in extents that do not all start a super cluster (rc=$rc): $out"; fi
chk "  and it reads back byte for byte" \
    "$("$T10" cat "$T/odd.dsk" '[1,4]ODD.TXT' 2>/dev/null | cmp -s - "$T/odd.txt" && echo same)" \
    "same"
# The RIB, though, is on a super-cluster boundary -- cluster 2, block 4, and
# 4 divided by the four blocks of a super cluster is 1, which is its CUP.
orb=$("$T10" ls -l "$T/odd.dsk" '[1,4]' | grep '^ODD\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
chk "  and the RIB itself does begin one" "$(( orb % 4 ))" "0"
out=$(tmo 60 "$T10" check "$T/odd.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and all of it checks clean"
else no "  and all of it checks clean: $(echo "$out"|grep '^  '|head -3)"; fi

# 111. THE BUG THE MONITOR FOUND.  A one-word file needs one data block, but a
#      cluster is two and the RIBs take one each, so it is given two clusters --
#      four blocks -- of which one is spare.  That block must be cleared, or it
#      keeps whatever was there before.  Poke something recognisable into it
#      first, so a writer that skips it fails loudly.
"$T10" poke "$T/clu.dsk" 6:0 777777777777 707070707070 >/dev/null 2>&1
printf 'X\n' > "$T/one.txt"
out=$(tmo 60 "$T10" put -a "$T/clu.dsk" '[1,4]ONE.TXT' "$T/one.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a file is written on a two-block-cluster pack"
else no "a file is written on a two-block-cluster pack (rc=$rc): $out"; fi
rb=$("$T10" ls -l "$T/clu.dsk" '[1,4]' | grep '^ONE\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
chk "its allocation is four blocks: two RIBs, a data block and a spare" \
    "$("$T10" ls -l "$T/clu.dsk" '[1,4]' | grep '^ONE\.TXT' | awk -F'\t' '{print $3}')" "4 blocks"
chk "and the SPARE block was cleared, not left as it was" \
    "$("$T10" dump -z -w 0 -n 1 "$T/clu.dsk" "$(( rb + 2 ))" | awk 'NR==2{print $2}')" \
    "000000000000"
chk "and so was the word after it" \
    "$("$T10" dump -z -w 1 -n 1 "$T/clu.dsk" "$(( rb + 2 ))" | awk 'NR==2{print $2}')" \
    "000000000000"
chk "the file still reads back" "$("$T10" cat "$T/clu.dsk" '[1,4]ONE.TXT' 2>/dev/null)" "X"
out=$(tmo 60 "$T10" check "$T/clu.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and it all checks clean"
else no "and it all checks clean: $(echo "$out"|grep '^  '|head -3)"; fi

# 112. A directory on that pack, which is the case the monitor complained about.
out=$(tmo 60 "$T10" mkdir "$T/clu.dsk" '[1,4,SUB]' 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a directory is made on a two-block-cluster pack"
else no "a directory is made on a two-block-cluster pack (rc=$rc): $out"; fi
drb=$("$T10" ls -l "$T/clu.dsk" '[1,4]' | grep '^SUB\.SFD' | sed 's/.*RIB //' | awk '{print $1}')
chk "its spare block is clear too" \
    "$("$T10" dump -z -w 0 -n 1 "$T/clu.dsk" "$(( drb + 2 ))" | awk 'NR==2{print $2}')" \
    "000000000000"
"$T10" put -a "$T/clu.dsk" '[1,4,SUB]IN.TXT' "$T/one.txt" >/dev/null 2>&1
chk "and it can receive a file" "$("$T10" cat "$T/clu.dsk" '[1,4,SUB]IN.TXT' 2>/dev/null)" "X"
out=$(tmo 60 "$T10" check "$T/clu.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and that checks clean"
else no "and that checks clean: $(echo "$out"|grep '^  '|head -3)"; fi

# ---------------------------------------------------------------------------
# Creating a structure.  TOPS-10 calls this REFRESH.
# ---------------------------------------------------------------------------

# 113. It makes something the INDEPENDENT checker accepts, which is the only
#      test worth having here: mkfs writes the HOM block, so nothing it wrote
#      can be judged by anything that trusts the HOM block.
out=$(tmo 60 "$T10" mkfs -b 1000 -s NEWSTR -U NEW0 "$T/mkfs.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "mkfs makes a structure"; else no "mkfs makes a structure (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" check "$T/mkfs.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and the checker accepts it"
else no "and the checker accepts it: $(echo "$out"|grep '^  '|head -3)"; fi
# 114a1. THE SEVEN SKELETON UFDs, in REFSTR's own order.  Every PPN is a COMMOD
#        symbol -- MFDPPN, SYSPPN, SPLPPN, XPNPPN, FFAPPN, NEWPPN, OLDPPN -- and
#        the reference pack's MFD begins with exactly these seven in exactly this
#        order, ahead of the ones CREDIR added later.  They are OCTAL: writing
#        XPNPPN's 10 as a decimal C literal made [12,1], a directory that looks
#        plausible and is not the one the monitor dumps crashes into.
chk "the MFD lists the seven UFDs REFRESH creates, in its order" \
    "$("$T10" ls "$T/mkfs.dsk" 2>/dev/null | tr '\n' ' ')" \
    "[1,1] [1,4] [3,3] [10,1] [1,2] [1,5] [1,3] "
# Each one's access code is a REFSTR line, and each is confirmed by the pack:
# MFDPRV for the MFD, SYSPRV for SYS: and the two spare SYSes, 777 for the
# spooling UFD ("infinitely writeable"), 750 for the crash UFD ("dont want
# people reading"), UFDPRT for the operator.
for ppn_prot in "[1,1] 555" "[1,4] 775" "[3,3] 777" "[10,1] 750" "[1,2] 775" "[1,5] 775" \
                "[1,3] 775"; do
	set -- $ppn_prot
	_rb=$("$T10" ls -l "$T/mkfs.dsk" | grep -F "$1	" | sed 's/.*RIB //' | awk '{print $1}')
	chk "  $1 carries protection $2" \
	    "$("$T10" dump -z -w 4 -n 1 "$T/mkfs.dsk" "$_rb" | awk 'NR==2{print $2}' | cut -c1-3)" \
	    "$2"
done
# 114a2. RIBUFD -- the RIB block of the directory a file appears in.  mkfs left it
#        zero in everything it created, and NOTHING HERE NOTICED: both readers
#        find a file through its directory ENTRY, so neither needs it, and the
#        checker had no opinion.  TOPS-10 noticed, the first time anything asked
#        for a wildcard:
#
#          .R DIRECT
#          *SYS:*.EXE
#          RIB error on DSKB0:[1,4].UFD[1,1]
#          %WLDLKP RIB or directory read error directory DSKB:[1,4]
#
#        A plain lookup of any one of those files worked, and still does.
_mfdrb=$("$T10" ls -l "$T/mkfs.dsk" | grep -F '[1,1]	' | sed 's/.*RIB //' | awk '{print $1}')
_sysrb=$("$T10" ls -l "$T/mkfs.dsk" | grep -F '[1,4]	' | sed 's/.*RIB //' | awk '{print $1}')
_bad=0
for _rb in $("$T10" ls -l "$T/mkfs.dsk" | sed 's/.*RIB //' | awk '{print $1}'); do
	_u=$(( 0$("$T10" dump -z -w 26 -n 1 "$T/mkfs.dsk" "$_rb" | awk 'NR==2{print $2}') ))
	[ "$_u" = "$_mfdrb" ] || _bad=$((_bad + 1))
done
chk "every skeleton UFD names the MFD in RIBUFD" "$_bad" "0"
_bad=0
for _rb in $("$T10" ls -l "$T/mkfs.dsk" '[1,4]' | sed 's/.*RIB //' | awk '{print $1}'); do
	_u=$(( 0$("$T10" dump -z -w 26 -n 1 "$T/mkfs.dsk" "$_rb" | awk 'NR==2{print $2}') ))
	[ "$_u" = "$_sysrb" ] || _bad=$((_bad + 1))
done
chk "and every skeleton file names [1,4]" "$_bad" "0"

# HOMPUF is the PRINTR UFD, which is SPLPPN, which is [3,3].
chk "and HOMPUF names the spooling UFD" \
    "$(( 0$("$T10" dump -z -w 37 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" \
    "$("$T10" ls -l "$T/mkfs.dsk" | grep -F '[3,3]	' | sed 's/.*RIB //' | awk '{print $1}')"
# 114a. THE SKELETON REFRESH MAKES.  A structure whose own SAT has no directory
#       entry is not finished, and this made one for a long time: mkfs wrote a
#       SAT.SYS RIB that nothing pointed at, and no HOME.SYS, BADBLK.SYS or
#       SWAP.SYS at all, so HOMHMS, HOMBAD and HOMSWP named nothing.
chk "[1,4] lists the four files REFRESH creates" \
    "$("$T10" ls "$T/mkfs.dsk" '[1,4]' | tr '\n' ' ')" \
    "SAT.SYS HOME.SYS SWAP.SYS BADBLK.SYS "
# RIBSIZ is REFSTR's CMPSIZ -- (clusters before the second RIB, times blocks per
# cluster, less one for the first RIB) times words per block -- and it lands on
# the reference pack's own numbers.  HOME.SYS and BADBLK.SYS do not depend on
# how big the unit is, so they are the same on any structure this makes.
chk "HOME.SYS is 3712 words in 40 blocks, as on a real pack" \
    "$("$T10" ls -l "$T/mkfs.dsk" '[1,4]' | awk -F'\t' '/^HOME.SYS/{print $2" "$3}')" \
    "3712 words 40 blocks"
chk "BADBLK.SYS is 1152 words in 20 blocks, likewise" \
    "$("$T10" ls -l "$T/mkfs.dsk" '[1,4]' | awk -F'\t' '/^BADBLK.SYS/{print $2" "$3}')" \
    "1152 words 20 blocks"
# The point of it all: every cluster the SAT calls used is now claimed by a
# file.  Before this, a created structure had thousands that were not.
chk "the SAT and the directory tree agree exactly" \
    "$(tmo 60 "$T10" check "$T/mkfs.dsk" 2>&1 | grep -c 'marked in use that no file claims')" \
    "0"
# HOME.SYS covers the home area -- block 0, both HOM blocks, both BAT blocks,
# the obsolete ISW blocks and the boots -- which is why it is the one file the
# monitor lets do I/O to block 0.  On a ten-block cluster that is blocks 0-19.
chk "and HOME.SYS is the file that owns block 0" \
    "$("$T10" dump -z -w 35 -n 1 "$T/mkfs.dsk" \
       "$(( 0$("$T10" dump -z -w 29 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" \
       | awk 'NR==2{print $2}')" "000200000000"
# The MFD's own RIB, against the reference pack's: MFDPRV rather than a
# directory's 775 ("ALL CAN READ, LOOKUP, BUT NOT CREATE"), the full skeleton
# status word, and the unlimited quota.  These were all zero, and zero in a
# directory's nine protection bits is no capability for anybody.
mfdrb=$("$T10" ls -l "$T/mkfs.dsk" | grep '^\[1,1\]' | sed 's/.*RIB //' | awk '{print $1}')
chk "the MFD carries MFDPRV" \
    "$("$T10" dump -z -w 4 -n 1 "$T/mkfs.dsk" "$mfdrb" | awk 'NR==2{print $2}' | cut -c1-3)" "555"
chk "and the skeleton status bits: directory, no-delete, no-failsafe, bad-checksum" \
    "$("$T10" dump -z -w 15 -n 1 "$T/mkfs.dsk" "$mfdrb" | awk 'NR==2{print $3}')" "000000,,660000"
# SAT.SYS is not a directory and gets the other skeleton pair: SYRDPR, which is
# what the reference pack gives SAT.SYS and HOME.SYS alike.
satrb=$("$T10" dump -z -w 28 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')
chk "SAT.SYS carries SYRDPR" \
    "$("$T10" dump -z -w 4 -n 1 "$T/mkfs.dsk" "$(( 0$satrb ))" | awk 'NR==2{print $2}' | cut -c1-3)" \
    "355"

# 114. THE GEOMETRY IS THE MONITOR'S ARITHMETIC, not a guess.  ONCMOD's GETSPU
#      computes the SAT blocks a unit needs as
#          nclusters / (MXSADA * 36) + 1,   MXSADA == 118
#      so the answer changes at 4248 clusters -- NOT at 4608, which is what a
#      whole 128-word block would give.  1000 blocks of 10 is 100 clusters and
#      wants one SAT block; 43000 blocks is 4300 clusters, which is between the
#      two thresholds and wants two.  A size like 5000 clusters cannot tell
#      118 from 128, and a mutant swapping them survived until this used one
#      that can.  Both computed here from the formula, not read off the tool.
chk "a small unit wants one SAT block" \
    "$(( 0$("$T10" dump -z -w 25 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" \
    "$(( 1000 / 10 / (118 * 36) + 1 ))"
tmo 60 "$T10" mkfs -b 43000 -s BIGGER -U BIG0 "$T/mkfs2.dsk" >/dev/null 2>&1
chk "a larger one wants two" \
    "$(( 0$("$T10" dump -z -w 25 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') ))" \
    "$(( 43000 / 10 / (118 * 36) + 1 ))"
# 114b. WHERE THE SWAPPING AREA GOES.  A SAT block maps cps clusters, so the unit
#       falls into spu regions, and on the reference pack every SAT block sits at
#       the first cluster of the region it maps.  A swapping area of about one
#       region's worth, placed just after the front matter, buries the start of
#       region 1 -- and the monitor then allocated AVAIL.SYS at exactly that
#       block, block 38480, on top of space the SAT said was in use.  `check` on
#       a booted pack reported it as blocks claimed twice.
#
#       There is exactly one place a contiguous area that size fits without
#       covering a region start: one cluster past one.  So HOMSLB's cluster,
#       less one, is a whole number of regions -- and with that, a booted pack
#       checks clean.  mkfs2.dsk has two SAT blocks, so it has regions to get
#       wrong; mkfs.dsk has one and keeps the area after the front matter.
sw2=$(( 0$("$T10" dump -z -w 23 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') ))
bpc2=$(( 0$("$T10" dump -z -w 17 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') ))
ncl2=$(( 0$("$T10" dump -z -w 12 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') * \
         0$("$T10" dump -z -w 13 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') / bpc2 ))
spu2=$(( 0$("$T10" dump -z -w 25 -n 1 "$T/mkfs2.dsk" 1 | awk 'NR==2{print $2}') ))
cps2=$(( (ncl2 - 1) / spu2 + 1 ))
chk "the swapping area starts one cluster past a SAT region boundary" \
    "$(( (sw2 / bpc2 - 1) % cps2 ))" "0"
chk "  and it is not at the very front, where it used to be" \
    "$([ "$(( sw2 / bpc2 ))" -gt "$cps2" ] && echo past || echo front)" "past"
out=$(tmo 60 "$T10" check "$T/mkfs2.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and that one checks clean too"
else no "and that one checks clean too: $(echo "$out"|grep '^  '|head -3)"; fi
# A super cluster is a cluster, which is what makes every cluster boundary a
# legal place for a RIB -- and what all five real packs do.
chk "a super cluster is a cluster" \
    "$("$T10" dump -z -w 12 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" \
    "$("$T10" dump -z -w 17 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')"
chk "and the unit is BSC x SCU blocks" \
    "$(( 0$("$T10" dump -z -w 12 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') * \
         0$("$T10" dump -z -w 13 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" "1000"

# 115. And it is USABLE, which is the part a HOM block alone would not prove.
"$T10" mkdir "$T/mkfs.dsk" '[1,4]' >/dev/null 2>&1
"$T10" put -a "$T/mkfs.dsk" '[1,4]HELLO.TXT' "$T/host.txt" >/dev/null 2>&1
"$T10" mkdir "$T/mkfs.dsk" '[1,4,SUB]' >/dev/null 2>&1
"$T10" put -a "$T/mkfs.dsk" '[1,4,SUB]IN.TXT' "$T/host.txt" >/dev/null 2>&1
chk "a new structure takes a directory and a file" \
    "$("$T10" cat "$T/mkfs.dsk" '[1,4]HELLO.TXT' 2>/dev/null)" "HELLO WRITER"
chk "and a nested one" "$("$T10" cat "$T/mkfs.dsk" '[1,4,SUB]IN.TXT' 2>/dev/null)" "HELLO WRITER"
out=$(tmo 60 "$T10" check "$T/mkfs.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and all of it still checks clean"
else no "and all of it still checks clean: $(echo "$out"|grep '^  '|head -3)"; fi
# What was written can be fingerprinted and verified like any other structure.
"$T10" manifest "$T/mkfs.dsk" > "$T/mkfs.mf" 2>/dev/null
out=$(tmo 60 "$T10" verify "$T/mkfs.dsk" "$T/mkfs.mf" 2>&1)
chk "and verifies against its own manifest" "$out" "0 differences"

# 115b. THE THREE THINGS THAT DECIDE WHETHER TOPS-10 WILL MOUNT IT.  A structure
#       can be perfectly readable by everything here and still be refused by the
#       monitor, and each of these was found by being refused:
#
#         HOMVSY   must say `TOPS-10`, or ONCMOD's CHKVSY calls it a foreign
#                  pack and considers the unit offline.  Twelve characters, as
#                  four SEVEN-bit bytes per word at VOLPTT's positions -- not
#                  SIXBIT, and not the packing anything else here uses.
#         HOMSRC   is the position in the SYS search list, "0...N", with -1
#                  meaning not in it.  Zero is a POSITION: a structure that
#                  leaves it zero claims first place beside the system disk and
#                  the monitor prints "% System search list errors".
#         BAT      blocks, one past each HOM block, or "both BAT blocks are bad"
#                  and the boot stops to ask about initializing them.
#
#       The expected words below are the ones a real pack carries.
chk "HOMVSY says TOPS-10, in VOLPTT's byte order" \
    "$("$T10" dump -z -w 123 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" "047524051520"
# `NEW0` in VOLPTT's byte order: N and E in the left halfword, W and 0 in the
# right.  Not the order anything else here packs text in.
chk "HOMVID carries the unit name" \
    "$("$T10" dump -z -w 117 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" "042516030127"
chk "HOMSRC says NOT in the SYS search list" \
    "$("$T10" dump -z -w 3 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" "777777777777"
chk "HOMSIC is not zero, which is the bad-home-blocks flag" \
    "$(( 0$("$T10" dump -z -w 20 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" \
    "$(( 0$("$T10" dump -z -w 25 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))"
# The BAT blocks sit one past each HOM block, and an empty one is word for word
# what a real pack carries: SIXBIT BAT, -(BLKCOD-BAFREG),,BAFREG, and CODBAT.
for b in 2 11; do
	chk "block $b is a BAT block" \
	    "$("$T10" dump -z -w 0 -n 1 "$T/mkfs.dsk" $b | awk 'NR==2{print $2}')" "424164000000"
	chk "  with the space-left word a real pack has" \
	    "$("$T10" dump -z -w 1 -n 1 "$T/mkfs.dsk" $b | awk 'NR==2{print $2}')" "777606000004"
	chk "  and CODBAT" \
	    "$("$T10" dump -z -w 126 -n 1 "$T/mkfs.dsk" $b | awk 'NR==2{print $2}')" "000000606060"
	chk "  identifying itself" \
	    "$(( 0$("$T10" dump -z -w 127 -n 1 "$T/mkfs.dsk" $b | awk 'NR==2{print $2}') ))" "$b"
done

# 115c. THREE MORE WORDS THE MONITOR READS AND A CREATED PACK LEFT ZERO.  These
#       are not label or search-list questions -- they are parameters MOVUNI
#       copies straight out of the HOM block into the unit data block, where the
#       rest of the monitor uses them without ever looking back:
#
#         HOMLOG   -> UNILOG, and the monitor tests UNILOG for zero to mean
#                  "UNIT IS NOT IN A FILE STRUCTURE".  Zero is a unit that does
#                  not admit to belonging to the structure it is the whole of.
#         HOMGRP   -> UNIGRP's left half, which FILUUO's CREAL4 takes as the
#                  number of blocks to allocate on a four-word ENTER.  Zero is
#                  an ENTER that allocates nothing.  30 is what ONCMOD's own
#                  GRPDEF table gives for an RP, beside the 10 blocks per
#                  cluster this also uses.
#         HOMPRV   is the previous unit in the ring.  HOMNXT is zero on a
#                  one-unit structure -- "last or only" -- but HOMPRV is NOT:
#                  ONCMOD's HOMWR1 hunts for the unit whose successor is this
#                  one and finds this one, which is what the reference pack has.
chk "HOMLOG names the unit within the structure" \
    "$("$T10" dump -z -w 7 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" \
    "$("$T10" sixbit -e NEW0 | awk '{print $1}')"
chk "HOMPRV points at this unit, because the ring is one long" \
    "$("$T10" dump -z -w 6 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" \
    "$("$T10" sixbit -e NEW0 | awk '{print $1}')"
chk "HOMNXT stays zero: there is no next unit" \
    "$("$T10" dump -z -w 5 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" "000000000000"
chk "HOMGRP is GRPDEF's 30 blocks, not zero" \
    "$(( 0$("$T10" dump -z -w 11 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" "30"
# HOMPT1 is a copy of the MFD's first retrieval pointer so a program can reach
# the MFD without reading its RIB.  One cluster, at the MFD's own cluster.  Word
# 34 and not 33: 33 is the unit-change pointer every RIB opens with.
chk "HOMPT1 copies the MFD's first retrieval pointer" \
    "$("$T10" dump -z -w 39 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" \
    "$("$T10" dump -z -w 34 -n 1 "$T/mkfs.dsk" \
       "$(( 0$("$T10" dump -z -w 38 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}') ))" \
       | awk 'NR==2{print $2}')"

# 115d. AND THE CHECKER NOW LOOKS AT HOMPT1, because it did not, and a structure
#       it called clean was one on which no program could open a file.  FILFND's
#       UFBLP2 hands STRPT1 -- loaded once at mount from HOMPT1 -- to SETFST,
#       which turns its cluster address into a block and reads there.  Zero is
#       block 0 of the disk, which is a stopcode.
cp "$T/mkfs.dsk" "$T/pt1.dsk"
# The MFD's cluster is read off the image rather than written down, so this
# does not have to be revisited every time the layout moves.
mfdclu=$(( 0$("$T10" dump -z -w 38 -n 1 "$T/pt1.dsk" 1 | awk 'NR==2{print $2}') / \
           0$("$T10" dump -z -w 17 -n 1 "$T/pt1.dsk" 1 | awk 'NR==2{print $2}') ))
"$T10" poke "$T/pt1.dsk" '1:39' 0 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/pt1.dsk" 2>&1)
if [ -z "${out##*HOMPT1 is zero*}" ]; then ok "check catches a zero HOMPT1"
else no "check catches a zero HOMPT1: $out"; fi
"$T10" poke "$T/pt1.dsk" '1:39' "$(printf '01%09o' $(( mfdclu + 3 )))" >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/pt1.dsk" 2>&1)
if [ -z "${out##*HOMPT1 names cluster*}" ]; then ok "and one that names the wrong cluster"
else no "and one that names the wrong cluster: $out"; fi
# The count field is deliberately NOT compared: COMMOD says only the cluster
# address may be believed, because extending the MFD changes the count without
# anyone coming back to the HOM block, and ONCMOD zeroes it on the way in.
"$T10" poke "$T/pt1.dsk" '1:39' "$(printf '07%09o' "$mfdclu")" >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/pt1.dsk" 2>&1)
if [ -n "${out##*HOMPT1*}" ]; then ok "but a stale count field is not a problem"
else no "but a stale count field is not a problem: $out"; fi

# 115e. HOW MANY EXTENTS A RIB CAN ACTUALLY DESCRIBE.  The limit used to be 32,
#       a number picked to be safely small, which then became the thing that
#       refused files a RIB could perfectly well have held.  It is derived now:
#       T10_RIB_NPTR pointer words -- 85 on a 128-word block, and computed from
#       the block size rather than written down -- less the unit-change pointer
#       every RIB opens with, less one per possible later change of unit, which
#       leaves 77.
#
#       A pack with alternating free clusters gives one extent per cluster, so a
#       file of this size needs about forty-six of them: more than the old limit
#       and fewer than the new one.
"$T10" mkfs -f -b 2000 -s MANY -U MANY0 "$T/many.dsk" >/dev/null 2>&1
# OR the SAT with an alternating mask: this MARKS clusters, never frees one, so
# every file already on the pack stays where it is and the free space becomes
# isolated singletons.
mw=""
for v in $("$T10" dump -z -w 0 -n 6 "$T/many.dsk" 50 | tail -6 | awk '{print $2}'); do
	mw="$mw $(printf '%012o' $(( 0$v | 0525252525252 )))"
done
# shellcheck disable=SC2086
"$T10" poke "$T/many.dsk" 50:0 $mw >/dev/null 2>&1
: > "$T/many.txt"
i=0
while [ $i -lt 5200 ]; do
	printf 'MANY EXTENTS LINE %04d PADDING PADDING PADDING PADDING.\n' $i >> "$T/many.txt"
	i=$((i + 1))
done
out=$(tmo 120 "$T10" put -a "$T/many.dsk" '[1,4]BIGGER.TXT' "$T/many.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a file needing more extents than the old limit is written"
else no "a file needing more extents than the old limit is written (rc=$rc): $out"; fi
mrb=$("$T10" ls -l "$T/many.dsk" '[1,4]' | grep '^BIGGER\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
nptr=$("$T10" dump -z -w 34 -n 80 "$T/many.dsk" "$mrb" | tail -n +2 | awk '$2!="000000000000"' \
       | wc -l | tr -d ' ')
chk "  and it took more than the 32 extents that used to be the ceiling" \
    "$([ "$nptr" -gt 32 ] && echo more || echo "$nptr")" "more"
chk "  and still fits inside one RIB, under the 77 that derive from T10_RIB_NPTR" \
    "$([ "$nptr" -le 77 ] && echo fits || echo "$nptr")" "fits"
chk "  and it reads back byte for byte" \
    "$("$T10" cat "$T/many.dsk" '[1,4]BIGGER.TXT' 2>/dev/null | cmp -s - "$T/many.txt" \
       && echo same)" "same"
out=$(tmo 120 "$T10" check "$T/many.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and forty-odd pointers all check clean"
else no "  and forty-odd pointers all check clean: $(echo "$out"|grep '^  '|head -3)"; fi

# 115f. AND BEYOND ONE RIB, THEY CHAIN.  A RIB holds 77 extents; past that the
#       extents are cut into SPANS, one per RIB, each beginning with its RIB and
#       ending with that RIB's redundant copy -- the same shape a single-RIB file
#       has, repeated, which is the shape FILIO's EXTRIB builds.
#
#       Every number here comes from the source and one of them is corroborated
#       by an artifact.  RIBFLR is zero in a prime RIB ("BLOCK 0 STARTS PRIME
#       RIB") and the data blocks of every earlier span in an extended one:
#       EXTRIB computes it as GETALC minus two, and GETALC has already taken off
#       two per RIB written, which is what makes it a count of DATA blocks rather
#       than of allocation.  On the monitor-written FRAG.TMP that came out 838;
#       a first RIB filled with single-cluster pointers on a ten-block-cluster
#       pack has 84 of them, 840 blocks, less two -- so this arrives at 838 too,
#       from the arithmetic rather than from the number.
#
#       10917 lines is not a round number by accident.  It makes the file 888
#       data blocks, which is 8 more than a whole number of ten-block clusters --
#       so the two blocks each span spends on its RIBs decide whether the file
#       needs 89 clusters or 90.  At almost any other size that arithmetic is
#       invisible, and a mutant that dropped it survived.
"$T10" mkfs -f -b 6000 -s CHAIN -U CHAIN0 "$T/ch.dsk" >/dev/null 2>&1
cw=""
for v in $("$T10" dump -z -w 0 -n 17 "$T/ch.dsk" 50 | tail -17 | awk '{print $2}'); do
	cw="$cw $(printf '%012o' $(( 0$v | 0525252525252 )))"
done
# shellcheck disable=SC2086
"$T10" poke "$T/ch.dsk" 50:0 $cw >/dev/null 2>&1
awk 'BEGIN{for(i=0;i<10917;i++)printf "CHAINED RIB LINE %05d PADDING PADDING PADDING PAD.\n",i}' \
	> "$T/ch.txt"
out=$(tmo 300 "$T10" put -a "$T/ch.dsk" '[1,4]CHAIN.TXT' "$T/ch.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "a file needing more extents than one RIB holds is written"
else no "a file needing more extents than one RIB holds is written (rc=$rc): $out"; fi
prb=$("$T10" ls -l "$T/ch.dsk" '[1,4]' | grep '^CHAIN\.TXT' | sed 's/.*RIB //' | awk '{print $1}')
xra=$("$T10" dump -z -w 28 -n 1 "$T/ch.dsk" "$prb" | awk 'NR==2{print $2}')
chk "  the prime RIB's RIBFLR is zero" \
    "$("$T10" dump -z -w 27 -n 1 "$T/ch.dsk" "$prb" | awk 'NR==2{print $2}')" "000000000000"
# RIBXRA: bit 0 says the RIB it sits in is extended, then the RIB number, the
# logical unit and the CLUSTER address.  Not a block number.
chk "  and its RIBXRA has the extended bit set" "$(( (0$xra >> 35) & 1 ))" "1"
chk "  and calls the next RIB number 1" "$(( (0$xra >> 27) & 0377 ))" "1"
xblk=$(( (0$xra & 037777777) * 10 ))
chk "  and that block really is a RIB of this file" \
    "$("$T10" dump -z -w 126 -n 1 "$T/ch.dsk" "$xblk" | awk 'NR==2{print $3}' | sed 's/.*,,//')" \
    "777777"
# The assertion that would catch an off-by-two: the extended RIB's RIBFLR must
# equal span 0's DATA blocks, which is span 0's own pointers less the two RIB
# blocks.  Derived from the prime RIB rather than written down.
sum=0
for v in $("$T10" dump -z -w 34 -n 84 "$T/ch.dsk" "$prb" | tail -n +2 \
           | awk '$2!="000000000000"{print $2}'); do
	sum=$(( sum + ((0$v >> 24) & 07777) ))
done
chk "  and the extended RIB RIBFLR equals span 0 data blocks" \
    "$(( 0$("$T10" dump -z -w 27 -n 1 "$T/ch.dsk" "$xblk" | awk 'NR==2{print $2}') ))" \
    "$(( sum * 10 - 2 ))"
chk "  and the last RIB's RIBXRA is zero, because nothing follows it" \
    "$("$T10" dump -z -w 28 -n 1 "$T/ch.dsk" "$xblk" | awk 'NR==2{print $2}')" "000000000000"
chk "  and the whole file reads back byte for byte" \
    "$("$T10" cat "$T/ch.dsk" '[1,4]CHAIN.TXT' 2>/dev/null | cmp -s - "$T/ch.txt" && echo same)" \
    "same"
# check follows RIBXRA itself, so a clean bill here means it walked both RIBs,
# held RIBALC against every pointer in the chain, and recomputed ninety checksums.
out=$(tmo 300 "$T10" check "$T/ch.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and the chain checks clean"
else no "  and the chain checks clean: $(echo "$out"|grep '^  '|head -3)"; fi
# Deleting it must free every cluster of every span -- so the count freed is
# RIBALC, which counts the whole file including all four RIB blocks, and not just
# the span the entry points at.
cbefore=$("$T10" free "$T/ch.dsk" | awk '/^clusters/{print $4}')
calc=$(( 0$("$T10" dump -z -w 9 -n 1 "$T/ch.dsk" "$prb" | awk 'NR==2{print $2}') ))
tmo 300 "$T10" del "$T/ch.dsk" '[1,4]CHAIN.TXT' >/dev/null 2>&1
chk "  and deleting it frees every span, all RIBALC of it" \
    "$(( $("$T10" free "$T/ch.dsk" | awk '/^clusters/{print $4}') - cbefore ))" "$(( calc / 10 ))"
out=$(tmo 300 "$T10" check "$T/ch.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and the structure checks clean after the delete"
else no "  and the structure checks clean after the delete: $(echo "$out"|grep '^  '|head -3)"; fi

# 115g. CRASH.EXE, WHICH ONLY AN OPERATOR CAN SIZE.  There is no default and
#       there cannot be one: ONCMOD asks (GETK4C) and its MONGEN entry for an RP
#       is -1, meaning ask.  So `-C K`, and without it there is no CRASH.EXE and
#       HOMCRS and HOMK4C stay zero -- which is a true statement rather than an
#       invented size.
#
#       With -C 512, what comes out matches the reference pack to the word.
#       ONCMOD turns K into blocks with `LSH T1,BLKSPK` and then `ADDI T1,4`
#       for an .EXE directory page, so 512K is 4100 data blocks; REFSTR creates
#       it with FILDO, as an ordinary file, so its redundant RIB goes immediately
#       after the last data block rather than at the end of the allocation.
chk "without -C there is no CRASH.EXE" \
    "$("$T10" ls "$T/mkfs.dsk" '[1,4]' | grep -c '^CRASH')" "0"
chk "  and HOMCRS stays zero" \
    "$("$T10" dump -z -w 33 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" "000000000000"
# -C 512 and not some smaller number: at 512K the file is 4100 data blocks and
# 4102 is NOT a whole number of clusters, so "the copy goes after the data" and
# "the copy goes at the end of the allocation" give different answers -- 4101 and
# 4109.  At 128K they coincide, and the mutant for it survived.  512 is also what
# the reference pack was refreshed with, so these are its numbers exactly.
"$T10" mkfs -f -b 8000 -C 512 -s CRS -U CRS0 "$T/crs.dsk" >/dev/null 2>&1
crb=$("$T10" ls -l "$T/crs.dsk" '[1,4]' | grep '^CRASH\.EXE' | sed 's/.*RIB //' | awk '{print $1}')
chk "-C 512 makes the reference pack's CRASH.EXE, to the word" \
    "$("$T10" ls -l "$T/crs.dsk" '[1,4]' | awk -F'\t' '/^CRASH.EXE/{print $2" "$3}')" \
    "524800 words 4110 blocks"
chk "  with SYNRPR, the protection REFSTR gives it" \
    "$("$T10" dump -z -w 4 -n 1 "$T/crs.dsk" "$crb" | awk 'NR==2{print $2}' | cut -c1-3)" "357"
chk "  and the skeleton status word the reference pack has, RIPDMP and all" \
    "$("$T10" dump -z -w 15 -n 1 "$T/crs.dsk" "$crb" | awk 'NR==2{print $3}')" "000000,,260000"
# The copy goes immediately after the data, not at the end of the allocation:
# the reference pack's has its RIBs at 70 and 4171 with 4100 blocks between.
chk "  and its redundant RIB sits right after the last data block" \
    "$("$T10" dump -z -w 126 -n 1 "$T/crs.dsk" "$(( crb + 4101 ))" \
       | awk 'NR==2{print $3}' | sed 's/.*,,//')" "777777"
chk "  HOMCRS names it" \
    "$(( 0$("$T10" dump -z -w 33 -n 1 "$T/crs.dsk" 1 | awk 'NR==2{print $2}') ))" "$crb"
chk "  and HOMK4C carries the K it was asked for" \
    "$(( 0$("$T10" dump -z -w 69 -n 1 "$T/crs.dsk" 1 | awk 'NR==2{print $2}') ))" "512"
# ...and the block that WOULD have held it under the other convention is empty.
chk "  and the end of its allocation is not a RIB" \
    "$("$T10" dump -z -w 126 -n 1 "$T/crs.dsk" "$(( crb + 4109 ))" | awk 'NR==2{print $3}' \
       | sed 's/.*,,//')" "000000"
out=$(tmo 60 "$T10" check "$T/crs.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and a structure with CRASH.EXE checks clean"
else no "  and a structure with CRASH.EXE checks clean: $(echo "$out"|grep '^  '|head -3)"; fi

# 116. Refusals.
out=$(tmo 60 "$T10" mkfs -b 1000 "$T/mkfs.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*use -f*}" ]; then ok "mkfs will not clobber without -f"
else no "mkfs will not clobber without -f (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" mkfs -b 4 "$T/tiny.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && ! died $rc; then ok "and refuses a unit too small to hold a structure"
else no "and refuses a unit too small to hold a structure (rc=$rc): $out"; fi

# 123. WRITING BEHIND ANOTHER PROCESS'S BACK.
#
# The likeliest way to destroy a structure with this toolkit is to write to a pack
# an emulator has attached: both write, neither knows.  SIMH takes no lock, so the
# only signal is that somebody else holds the file open, which /proc will say.
# Compared by device and inode, so a relative path or a symlink cannot slip past.
cp "$T/mkfs.dsk" "$T/busy.dsk"
printf 'x\n' > "$T/busy.txt"
# Hold it open on fd 9 in a subshell, and try to write.
out=$( (exec 9<> "$T/busy.dsk"; tmo 60 "$T10" put -a "$T/busy.dsk" '[1,4]B.TXT' "$T/busy.txt" 2>&1) ); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*is open by pid*}" ]; then ok "writing to an image another process holds is refused"
else no "writing to an image another process holds is refused (rc=$rc): $out"; fi
# It must be overridable: a false positive cannot be a wall.
out=$( (exec 9<> "$T/busy.dsk"; T10FS_IGNORE_INUSE=1 tmo 60 "$T10" put -a "$T/busy.dsk" '[1,4]B.TXT' "$T/busy.txt" 2>&1) ); rc=$?
if [ $rc -eq 0 ]; then ok "  and T10FS_IGNORE_INUSE overrides it"
else no "  and T10FS_IGNORE_INUSE overrides it (rc=$rc): $out"; fi
# READING is untouched: a pack being written by an emulator is inconsistent to
# read, but reading it destroys nothing, so it is not blocked.
out=$( (exec 9<> "$T/busy.dsk"; tmo 60 "$T10" ls "$T/busy.dsk" '[1,4]' 2>&1) ); rc=$?
if [ $rc -eq 0 ]; then ok "  and reading is not blocked"
else no "  and reading is not blocked (rc=$rc): $out"; fi
# And with nobody holding it, a write goes through as before.
out=$(tmo 60 "$T10" put -a "$T/busy.dsk" '[1,4]C.TXT' "$T/busy.txt" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and an unheld image still writes"
else no "  and an unheld image still writes (rc=$rc): $out"; fi

# 122. THE BAT BLOCK, and damage invented to exercise it.
#
# No drive here has ever had a bad region, so the only way to read the bad-region
# machinery is to fabricate some.  COMMOD: BAFFIR's RH says where the pairs start
# and its LH is a NEGATIVE count of the words available for them; BAFNBR (word 2,
# bits 9-17) is the regions the MAP program found and BAFCNT (word 3) those the
# monitor appended.  Each is a TWO-word entry, so the invariant is
# 2 x (BAFNBR + BAFCNT) against what BAFFIR allows.
chk "mkfs writes BAFFIR the way a real pack has it" \
    "$(tmo 60 "$T10" dump -z -w 1 -n 1 "$T/mkfs.dsk" 2 | awk 'NR==2{print $2}')" \
    "777606000004"
cp "$T/mkfs.dsk" "$T/bat.dsk"
# Three regions from MAP (bits 9-17, so 3<<18) with 14 bad blocks, two from the
# monitor: five pairs, ten words, and 122 available.  Legal.
tmo 60 "$T10" poke "$T/bat.dsk" 2:2 000003000014 >/dev/null 2>&1
tmo 60 "$T10" poke "$T/bat.dsk" 2:3 000000000002 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bat.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "invented bad regions that fit are accepted"
else no "invented bad regions that fit are accepted: $(echo "$out"|grep '^  '|head -1)"; fi
# Now claim more damage than the block could hold.
tmo 60 "$T10" poke "$T/bat.dsk" 2:2 000400000014 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bat.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*bad regions*}" ]; then ok "and more damage than the block can hold is caught"
else no "and more damage than the block can hold is caught (rc=$rc)"; fi
# AND MORE THAN BAFFIR SAYS IS AVAILABLE, WHICH IS A DIFFERENT CLAIM.  On a block
# `mkfs` wrote the two are the same test: BAFFIR allows 122 words from word 4, and
# word 4 + 122 is exactly the code word, so "past the block" and "past what BAFFIR
# allows" coincide -- and a mutant that removed the BAFFIR half survived, because
# the other half caught it anyway.  Shrinking BAFFIR's count to 20 words separates
# them: eleven pairs is 22 words, over BAFFIR's 20, and still nowhere near the end
# of the block.  A BAT block is entitled to reserve less than the whole block.
tmo 60 "$T10" poke "$T/bat.dsk" 2:1 777754000004 >/dev/null 2>&1   # -20,,4
tmo 60 "$T10" poke "$T/bat.dsk" 2:2 000013000014 >/dev/null 2>&1   # 11 regions
tmo 60 "$T10" poke "$T/bat.dsk" 2:3 000000000000 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bat.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*only 20 are available*}" ]; then
	ok "and more regions than BAFFIR reserves room for is caught on its own"
else
	no "and more regions than BAFFIR reserves room for is caught on its own (rc=$rc): $(echo "$out"|grep '^  '|head -1)"
fi
# AND A COMPLETE ENTRY, in both of its formats.  The address in word 1 is 27 bits
# when BAPNTP (bit 21 of word 0) is set and only the low 18 when it is not --
# CHKBAT's `TLZ BATMSK`, then `TDNN BAPNTP / HRRZS`.  The two widths explain each
# other: 18 bits reaches 262143 blocks and an RP06 is 307800, so an old-style
# entry cannot address the whole drive.  The same address word with one flag bit
# changed must therefore give different answers.
cp "$T/mkfs.dsk" "$T/bate.dsk"
tmo 60 "$T10" poke "$T/bate.dsk" 2:2 000001000004 >/dev/null 2>&1  # 1 region from MAP
tmo 60 "$T10" poke "$T/bate.dsk" 2:4 003000040000 >/dev/null 2>&1  # 4 blocks, NEW style
# 000001,,000764: new style reads (1 << 18) + 500 = 262644, past this 1000-block
# fixture; old style keeps only the right half, 500, which is inside it.
tmo 60 "$T10" poke "$T/bate.dsk" 2:5 000001000764 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bate.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*covers 4 blocks*}" ]; then ok "a new-style bad region past the unit is caught, with its block count"
else no "a new-style bad region past the unit is caught, with its block count (rc=$rc)"; fi
tmo 60 "$T10" poke "$T/bate.dsk" 2:4 003000000000 >/dev/null 2>&1  # clear BAPNTP
out=$(tmo 60 "$T10" check "$T/bate.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "  and old style reads the same word as 18 bits, in range"
else no "  and old style reads the same word as 18 bits, in range: $(echo "$out"|grep '^  '|head -1)"; fi

# A BAT block whose pairs start outside it.
cp "$T/mkfs.dsk" "$T/bat2.dsk"
tmo 60 "$T10" poke "$T/bat2.dsk" 2:1 777606000200 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bat2.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*not inside the block*}" ]; then ok "and pairs starting outside the block"
else no "and pairs starting outside the block (rc=$rc)"; fi
# And a BAT block that is not one.
cp "$T/mkfs.dsk" "$T/bat3.dsk"
tmo 60 "$T10" poke "$T/bat3.dsk" 2:126 000000000000 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/bat3.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*BAT block after the HOM block*}" ]; then ok "and a BAT block with the wrong code word"
else no "and a BAT block with the wrong code word (rc=$rc)"; fi

# 121. HOMUN1, and the checker looking at it.
#
# HOMUN1 is the logical unit the MFD begins on, and the monitor TRUSTS it rather
# than deriving it -- ONCMOD compares this unit's number against it and returns
# at once if they differ, meaning "no MFD here".  HOMMFD says the same thing
# indirectly, as a structure-wide block, so the two are a checkable invariant.
# It was transcribed and read by nothing until the source was gone through.
chk "HOMUN1 is zero on a single-unit structure the MFD starts on" \
    "$(tmo 60 "$T10" dump -z -w 40 -n 1 "$T/mkfs.dsk" 1 | awk 'NR==2{print $2}')" \
    "000000000000"
# Point it at a unit that does not hold the MFD and the checker must object.
cp "$T/mkfs.dsk" "$T/un1.dsk"
tmo 60 "$T10" poke "$T/un1.dsk" 1:40 000000000003 >/dev/null 2>&1
out=$(tmo 60 "$T10" check "$T/un1.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*HOMUN1*}" ]; then ok "check objects when HOMUN1 names the wrong unit"
else no "check objects when HOMUN1 names the wrong unit (rc=$rc)"; fi
# And the units of a multi-unit structure must agree about it.
cp "$T/u0.dsk" "$T/m0.dsk"; cp "$T/u1.dsk" "$T/m1.dsk"
tmo 60 "$T10" poke "$T/m1.dsk" 1:40 000000000001 >/dev/null 2>&1
out=$(tmo 60 "$T10" check -u "$T/m1.dsk" "$T/m0.dsk" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*says the MFD begins*}" ]; then ok "and when two units disagree about it"
else no "and when two units disagree about it (rc=$rc): $(echo "$out"|grep '^  '|head -1)"; fi

# 120. A SAVE SET'S CONTINUATION RECORDS MUST SAY WHERE THEIR DATA GOES.
#
# BACKUP places a continuation record's data from F$RDW: `ASH T1,-7 / AOS T1`
# turns it into the file-relative block.  Left zero, every record claims block 1
# and BACKUP overwrites the same block -- `%BKPPBR Prior block repeated`, and a
# 2048-word file restores as one block.  And the READER discards anything past
# 256 words in a FIRST record (BACKRS's NORMAL, `CAILE P1,400`), so the cap and
# F$RDW are both required: with only one of them nothing improves.
#
# Verified under the emulator: DEC's BACKUP restores a 2048-word file written
# this way to 16 blocks, byte-identical.  Without it, 2 blocks.  See validation.md.
tmo 60 "$T10" mkfs -f -b 4000 -c 10 -s TST -U TST0 "$T/sv.dsk" >/dev/null 2>&1
: > "$T/big.txt"
i=0
while [ $i -lt 900 ]; do printf 'SAVE SET RECORD SPANNING TEST LINE\n' >> "$T/big.txt"; i=$((i + 1)); done
tmo 60 "$T10" put -a "$T/sv.dsk" '[1,4]BIG.TXT' "$T/big.txt" >/dev/null 2>&1
tmo 60 "$T10" save "$T/sv.dsk" "$T/sv.tap" '[1,4]BIG.TXT' >/dev/null 2>&1
# Record 1 is the file's first: capped at 400 octal data words.
chk "a save set's first record carries at most 256 data words" \
    "$(tmo 60 "$T10" tape -r 1 "$T/sv.tap" | awk 'NR==7{print $2}')" "000000000400"
chk "  and its F\$RDW is zero -- it starts at word 0" \
    "$(tmo 60 "$T10" tape -r 1 "$T/sv.tap" | awk 'NR==15{print $2}')" "000000000000"
# Record 2 continues at word 256 = 400 octal, and record 3 at 256+512 = 1400.
chk "  the next record says it starts at word 256" \
    "$(tmo 60 "$T10" tape -r 2 "$T/sv.tap" | awk 'NR==15{print $2}')" "000000000400"
chk "  and the one after that at word 768" \
    "$(tmo 60 "$T10" tape -r 3 "$T/sv.tap" | awk 'NR==15{print $2}')" "000000001400"
# The attributes BACKUP reads back, per its own writer (see BK_IOASL).  BIG.TXT
# went in as text, so its RIB mode is an ASCII one: A$LENG must be in BYTES,
# five to the word, and A$BSIZ must be 7.  Getting this wrong earned
# `%BKPSCE Size copy error` from BACKUP -- it divides A$LENG by five and compares
# against the file it just wrote.
# THE ATTRIBUTES ARE NOT AT FIXED WORDS.  The O$FILE block sits after the path
# name block, whose length depends on the name -- `BIG` packs into fewer words
# than `SYSTEM` -- so it is found by its control word, 000002000037, and read
# relative to that.  Hardcoding the offsets made three good checks fail.
attr() { # attr <A$ offset>
	tmo 60 "$T10" tape -r 1 "$T/sv.tap" |
		awk -v k="$1" '$2=="000002000037"{n=NR} n && NR==n+1+k{print $2; exit}'
}
chk "A\$LENG is the length in BYTES for an ASCII-mode file" \
    "$(( 0$(attr 5) ))" "$(wc -c < "$T/big.txt")"
chk "  and A\$BSIZ says seven-bit bytes" "$(( 0$(attr 6) ))" "7"
alc=$(tmo 60 "$T10" ls -l "$T/sv.dsk" '[1,4]' | awk '$1=="BIG.TXT"{print $4}')
chk "  and A\$ALLS is the allocation in words, blocks x 128" \
    "$(( 0$(attr 3) ))" "$(( alc * 128 ))"

# And it still round-trips through this project's own reader.  `-x` wants a
# directory that exists and names what it writes after the full spec, and the
# file went in as text so it has to come out that way.
mkdir -p "$T/svout"
tmo 60 "$T10" saveset -a -x "$T/svout" "$T/sv.tap" >/dev/null 2>&1
if cmp -s "$T/big.txt" "$T/svout/DSK_1_4_BIG.TXT"; then
	ok "  and the save set still reads back byte-identical here"
else
	no "  and the save set still reads back byte-identical here"
fi

# 119. RIBUNI: -S fills it, and nothing fills it without -S.
#
# The last RIB word that differed from a monitor-written file for a reason other
# than "these are two different files".  It is two fields: LH a bitmask of the
# drives that wrote the file, RH the processor's APR serial.  FILUUO blanks the
# whole word when the serial disagrees with the running machine, so there is no
# honest default and a mask without a serial would be discarded -- hence all or
# nothing.  See T10_RIB_UNI.
printf 'RIBUNI\n' > "$T/uni.txt"
tmo 60 "$T10" mkfs -f -b 4000 -c 10 -s TST -U TST0 "$T/uni.dsk" >/dev/null 2>&1
rib=$(tmo 60 "$T10" put -a "$T/uni.dsk" '[1,4]NOS.TXT' "$T/uni.txt" 2>/dev/null |
      sed -n 's/.*block \([0-9]*\)$/\1/p')
chk "without -S, RIBUNI is left blank" \
    "$(tmo 60 "$T10" dump -z -w 11 -n 1 "$T/uni.dsk" "$rib" | awk 'NR==2{print $2}')" \
    "000000000000"
rib=$(tmo 60 "$T10" put -a -S 10001 "$T/uni.dsk" '[1,4]YES.TXT' "$T/uni.txt" 2>/dev/null |
      sed -n 's/.*block \([0-9]*\)$/\1/p')
# 000001,,010001 -- drive 0 in the left half, 4097 in the right, which is exactly
# what DEC's own DIRECT.EXE carries on the reference pack.
chk "with -S 10001, RIBUNI is drive 0 and serial 4097" \
    "$(tmo 60 "$T10" dump -z -w 11 -n 1 "$T/uni.dsk" "$rib" | awk 'NR==2{print $2}')" \
    "000001010001"
out=$(tmo 60 "$T10" put -a -S 0 "$T/uni.dsk" '[1,4]ZED.TXT' "$T/uni.txt" 2>&1); rc=$?
if [ $rc -ne 0 ] && [ -z "${out##*APR serial*}" ]; then ok "and -S 0 is refused rather than meaning blank"
else no "and -S 0 is refused rather than meaning blank (rc=$rc): $out"; fi
out=$(tmo 60 "$T10" check "$T/uni.dsk" 2>&1); rc=$?
if [ $rc -eq 0 ]; then ok "and a structure with RIBUNI set checks clean"
else no "and a structure with RIBUNI set checks clean: $(echo "$out"|grep '^  '|head -2)"; fi

# 117. EVERY DIRECTORY mkfs MAKES CAN RECEIVE A FILE.
#
# Five of the seven skeleton UFDs used to get a hardcoded ONE CLUSTER, which is
# fine at the ten blocks per cluster a real pack uses and is one block at -c 1 --
# and one block is the RIB, with nowhere for an entry and no room for the copy.
# The directories were created, `check` called the structure clean, and `put`
# reported that the directory owned zero data blocks, which reads like a bug in
# `put`.  See MK_DIRMIN.
printf 'HELLO\n' > "$T/dirmin.txt"
for c in 1 2 3 10; do
	tmo 60 "$T10" mkfs -f -b 4000 -c "$c" -s TST -U TST0 "$T/dm$c.dsk" >/dev/null 2>&1
	bad=
	grew=
	for ppn in '[1,1]' '[1,4]' '[3,3]' '[10,1]' '[1,2]' '[1,5]' '[1,3]'; do
		# The block count across the put, not just the put's exit status:
		# growth would take a directory that was born with no room and
		# simply enlarge it, which reads as success and leaves MK_DIRMIN
		# untested.  A skeleton UFD must have the room ALREADY.
		_was=$("$T10" ls -l "$T/dm$c.dsk" |
		       awk -v p="$ppn" '$1==p{print $4}')
		tmo 60 "$T10" put -a "$T/dm$c.dsk" "$ppn""D.TXT" "$T/dirmin.txt" >/dev/null 2>&1 ||
			bad="$bad $ppn"
		_now=$("$T10" ls -l "$T/dm$c.dsk" |
		       awk -v p="$ppn" '$1==p{print $4}')
		[ "$_was" = "$_now" ] || grew="$grew $ppn"
	done
	if [ -z "$bad" ]; then ok "mkfs -c $c: every skeleton UFD can receive a file"
	else no "mkfs -c $c: every skeleton UFD can receive a file -- these could not:$bad"; fi
	if [ -z "$grew" ]; then ok "  and none of them had to grow to do it"
	else no "  and none of them had to grow to do it -- these grew:$grew"; fi
	out=$(tmo 60 "$T10" check "$T/dm$c.dsk" 2>&1); rc=$?
	if [ $rc -eq 0 ]; then ok "  and it still checks clean afterwards"
	else no "  and it still checks clean afterwards: $(echo "$out" | grep '^  ' | head -2)"; fi
done

# 118. A DAMAGED MANIFEST IS A DAMAGED MANIFEST, not a changed file.
#
# `verify` read its numbers with bare strtoull, so `-1` became
# 18446744073709551615 and the file was reported as CHANGED -- the same
# confusion the magic-line check exists to prevent, one field further down.
tmo 60 "$T10" manifest "$T/dm10.dsk" > "$T/mf.txt" 2>/dev/null
for bogus in '-1' '99999999999999999999999' '0x10' '12abc'; do
	awk -v b="$bogus" 'NR==1{print; next} /^f /&&!d{$2=b; d=1} {print}' \
	    "$T/mf.txt" > "$T/mfbad.txt"
	out=$(tmo 60 "$T10" verify "$T/dm10.dsk" "$T/mfbad.txt" 2>&1); rc=$?
	if [ $rc -ne 0 ] && [ -z "${out##*not a manifest line*}" ]; then
		ok "verify rejects '$bogus' as a malformed line"
	else
		no "verify rejects '$bogus' as a malformed line (rc=$rc): $(echo "$out" | head -1)"
	fi
done
# ...and a good one still passes, so the tightening did not break the format.
out=$(tmo 60 "$T10" verify "$T/dm10.dsk" "$T/mf.txt" 2>&1); rc=$?
if [ $rc -eq 0 ] && [ -z "${out##*0 differences*}" ]; then ok "and an intact manifest still verifies"
else no "and an intact manifest still verifies (rc=$rc): $out"; fi

#
# THE DOCUMENTED COUNT MUST BE THIS COUNT.  README, HANDOFF and validation.md
# each state how many checks this runs, by hand, in prose -- and three of those
# numbers were found stale at once during a review: 307 in two places long after
# it was 379, and 97 mutants long after it was 136.  A number nothing verifies
# is a number that drifts, and a stale one in a validation document is worse
# than none, because it is read as a measurement.
#
# Not a `chk`, and not counted: it is a statement about the repository rather
# than about the code, and it must not change the total it is checking.
#
for doc in README.md HANDOFF.md docs/validation.md; do
	[ -f "$doc" ] || continue
	bad=$(grep -oE '[0-9]{2,4} checks' "$doc" | grep -v "^$pass checks" | sort -u)
	[ -z "$bad" ] || {
		echo
		echo "STALE: $doc says '$bad'; this run is $pass checks"
		fail=$((fail + 1))
	}
done

echo
echo "passed $pass, failed $fail"
[ "$fail" -eq 0 ]
