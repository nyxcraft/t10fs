#!/bin/sh
# prove.sh -- collect independent evidence that a created pack is correct.
#
#   sh tests/prove.sh <t10fs> <pack> <reference-image> <logdir>
#
# `make test` proves t10fs agrees with itself.  `make oracle` proves it agrees
# with a real pack.  This proves the harder direction: that a structure t10fs
# CREATED is one that 1989 DEC software will accept, allocate in, and still agree
# with afterwards.  Everything it asserts is judged by something that is not this
# project -- DSKRAT, DIRECT, the monitor's own allocator, or plain byte equality
# against a file that came out of DEC's own distribution.
#
# It is not part of `make test`: it needs SIMH, expect, a reference image, and
# the better part of an hour.
set -u
T10=$1
PACK=$2
IMAGE=$3
LOG=$4
DIR=$(dirname "$PACK")
# A hard wall-clock cap per boot; see tests/with-timeout.sh for the 41-hour
# run that made it necessary.  Override with CAP= for a slow machine.
CAP=${CAP:-5400}
pass=0
fail=0

ok()   { pass=$((pass + 1)); echo "  ok    $*"; }
bad()  { fail=$((fail + 1)); echo "  FAIL  $*"; }
head_() { echo; echo "== $*"; }

mkdir -p "$LOG" || exit 2

# STRIP CR *AND* DEL.  This all comes off a pty, and the CTY pads after every
# CRLF with a \177, so every line arrives as \r \n \177 <text>.  A pattern
# anchored with ^ therefore never matches anything, which cost a whole run here:
# the size comparison reported "could not parse any sizes" over a log that had a
# perfectly good directory listing in it.  bootable.exp pays this same tax in its
# prompt regex; this is the parsing half of the same fact.
clean_() { tr -d '\r\177' < "$1"; }

# COMPARE TEXT, NOT BYTES.  COPY in ASCII mode is entitled to re-pack the final
# partial word, so trailing padding may differ; the text may not.  Used for every
# file the monitor copied from SYSTEM.CMD.
text_same() { # text_same <a> <b>
	tr -d '\000' < "$1" | sed -e 's/[ \t]*$//' > "$LOG/_a.txt" &&
		tr -d '\000' < "$2" | sed -e 's/[ \t]*$//' > "$LOG/_b.txt" &&
		diff -q "$LOG/_a.txt" "$LOG/_b.txt" >/dev/null
}

# DSKRAT's verdict, read the way DSKRAT writes it.
#
# It reports THREE conditions and they are not equally serious:
#
#   multiply used   two files own the same cluster.  Data loss.  Never acceptable.
#   free            a file owns a cluster the SAT says is free.  It will be handed
#                   out again.  Never acceptable.
#   lost            a cluster the SAT says is in use that no file owns.  Wasted
#                   space, and nothing more -- nobody can be given it and nobody
#                   loses anything.
#
# So this asserts the first two are ZERO, and for the third it asserts DSKRAT and
# t10fs's own `check` arrive at the SAME NUMBER, which is the real content: two
# implementations that share no code walking the same bitmap and the same
# retrieval pointers and accounting for the space identically.
#
# It also requires END OF PASS before believing any of it.  A DSKRAT that never
# ran prints no complaints either, and a check that passes because it tested
# nothing is the failure mode this project keeps writing down.
dskrat_verdict() { # dskrat_verdict <label> <section-file> <expected-lost>
	lbl=$1
	sec=$2
	want=$3
	if ! grep -q 'END OF PASS' "$sec"; then
		bad "$lbl: DSKRAT did not run to completion -- read $sec"
		return
	fi
	grep -q 'THERE ARE NO MULTIPLY USED CLUSTERS' "$sec" &&
		ok "$lbl: no cluster belongs to more than one file" ||
		bad "$lbl: DSKRAT found MULTIPLY USED clusters -- read $sec"
	grep -q 'THERE ARE NO FREE CLUSTERS' "$sec" &&
		ok "$lbl: no file owns a cluster the SAT calls free" ||
		bad "$lbl: DSKRAT found clusters in files that the SAT calls free -- read $sec"
	got=$(awk '/TOTAL NUMBER OF LOST CLUSTERS/{gsub(/[^0-9]/, "", $NF); print $NF}' "$sec")
	got=${got:-0}
	if [ "$got" = "$want" ]; then
		ok "$lbl: $got reserved-but-unowned clusters, the same number t10fs check reports"
	else
		bad "$lbl: DSKRAT says $got lost clusters, t10fs check says $want"
	fi
}

# ---------------------------------------------------------------- boot 1
head_ "boot 1: DSKRAT, then let TOPS-10 write, then DSKRAT again"
BOOTDIR=$DIR PROVE_PHASE=write sh tests/with-timeout.sh "$CAP" \
	expect tests/prove.exp > "$LOG/write.log" 2>&1
rc=$?
[ "$rc" -eq 124 ] && echo "  NOTE: the write boot hit the ${CAP}s cap and was killed"
echo "  (log: $LOG/write.log)"

grep -q '### write phase finished' "$LOG/write.log" &&
	ok "the write phase ran to completion" ||
	bad "the write phase did not finish -- see $LOG/write.log"

# What t10fs itself thinks is reserved-but-unowned, for DSKRAT to be held against.
# `check` prints this as a line of prose because it is not an error; a structure
# is entitled to have space set aside that no file claims, and this pack does --
# the 400-block boot area mkboot reserves so that nothing is ever allocated on
# top of the bootstrap.  Absent line means none, which is what a REFERENCE pack
# reports: on a real DEC structure every in-use cluster belongs to some file.
$T10 check "$PACK" > "$LOG/check-before.txt" 2>&1
UNOWNED=$(awk '/marked in use that no file claims/{print $1}' "$LOG/check-before.txt")
UNOWNED=${UNOWNED:-0}
echo "  (t10fs check accounts for every in-use cluster except $UNOWNED)"

for n in 1 2; do
	clean_ "$LOG/write.log" | awk -v n="$n" '/DSKRAT #/{c++} c==n' > "$LOG/dskrat$n.txt"
	dskrat_verdict "DSKRAT #$n" "$LOG/dskrat$n.txt" "$UNOWNED"
done

# ------------------------------------------------- what TOPS-10 wrote, read back
head_ "the two files the MONITOR allocated and wrote, read back by t10fs"
$T10 get -f "$IMAGE" '[1,4]SYSTEM.CMD' "$LOG/src.CMD" >/dev/null 2>&1
$T10 get -f "$IMAGE" '[1,4]DIRECT.EXE' "$LOG/src.EXE" >/dev/null 2>&1

if $T10 get -f "$PACK" '[1,2]PROOF.EXE' "$LOG/got.EXE" >/dev/null 2>&1; then
	# The .EXE is the strict one.  COPY moved it in image mode, so every one of
	# those 17408 words has to come back bit for bit -- through DEC's allocator
	# on our SAT, into retrieval pointers DEC wrote, read by our reader.
	cmp -s "$LOG/src.EXE" "$LOG/got.EXE" &&
		ok "PROOF.EXE: 140 blocks written by TOPS-10, read back byte-identical to DEC's original" ||
		bad "PROOF.EXE differs from the DIRECT.EXE it was copied from"
else
	bad "PROOF.EXE is not there -- the monitor's write did not survive"
fi

if $T10 get -f "$PACK" '[1,2]PROOF.TXT' "$LOG/got.TXT" >/dev/null 2>&1; then
	# The text one is compared on content, not bytes: COPY moved it in ASCII
	# mode and is entitled to re-pack the final partial word.  A difference in
	# trailing padding is COPY being COPY; a difference in the text is not.
	if text_same "$LOG/src.CMD" "$LOG/got.TXT"; then
		ok "PROOF.TXT: written by TOPS-10, reads back with the same text"
	else
		bad "PROOF.TXT text differs from SYSTEM.CMD -- see $LOG/_a.txt and $LOG/_b.txt"
	fi
else
	bad "PROOF.TXT is not there -- the monitor's write did not survive"
fi

# --------------------------------------------------------- DIRECTORY GROWTH
#
# A directory that outgrows its blocks has to take more, and this is the part of
# that no amount of self-consistency can settle: whether DEC's software accepts
# the result, and whether ours accepts DEC's.  `bootable` prepared both halves --
# [1,2] grown by t10fs to 520 entries, [1,5] left exactly full at 512.
#
head_ "directory growth: [1,2] was grown by t10fs, [1,5] was left for TOPS-10"
clean_ "$LOG/write.log" > "$LOG/write.txt"

# 1. THE MONITOR READING WHAT WE GREW.  G520.TXT's directory entry is in a block
#    that growth added, so finding it at all means TOPS-10 followed the second
#    retrieval pointer of a directory this project extended.
grep -q '^G520  *TXT' "$LOG/write.txt" &&
	ok "DIRECT found G520.TXT, whose entry is in a block t10fs added" ||
	bad "the monitor could not find an entry past the grown boundary -- read $LOG/write.txt"
grep -q 'grown here by t10fs' "$LOG/write.txt" &&
	ok "and TYPE read the file's data through that entry" ||
	bad "the monitor found the entry but could not read the file -- read $LOG/write.txt"

# 2. THE MONITOR WRITING INTO WHAT WE GREW.  FILUUO put a new entry in the slack
#    our growth created, which is the assertion that our arithmetic about where
#    the directory now ends agrees with the monitor's.
if $T10 get -f "$PACK" '[1,2]GROWN.TXT' "$LOG/grown.TXT" >/dev/null 2>&1; then
	text_same "$LOG/src.CMD" "$LOG/grown.TXT" &&
		ok "GROWN.TXT: TOPS-10 created a file in the space t10fs added, and it reads back" ||
		bad "GROWN.TXT is there but its text differs from SYSTEM.CMD"
else
	bad "TOPS-10 could not create a file in the directory t10fs grew"
fi

# 3. TOPS-10 GROWING A DIRECTORY ITSELF, and us reading the result.  [1,5] was
#    exactly full, so the monitor had to extend it with its own code.  Nothing
#    here assumes DEC extends the way this writer does -- the increment is
#    reported rather than asserted -- but every entry must still be listable and
#    the file must still read, or our reader does not understand their layout.
B5=$($T10 ls -l "$PACK" | awk '/^\[1,5\]/{print $4}')
echo "  (t10fs grew [1,2] one cluster at a time; TOPS-10 left [1,5] at ${B5:-?} blocks)"
if $T10 get -f "$PACK" '[1,5]DECGRW.TXT' "$LOG/decgrew.TXT" >/dev/null 2>&1; then
	text_same "$LOG/src.CMD" "$LOG/decgrew.TXT" &&
		ok "DECGRW.TXT: TOPS-10 extended a full directory, and t10fs reads the file it put there" ||
		bad "DECGRW.TXT is there but its text differs from SYSTEM.CMD"
else
	bad "TOPS-10 could not extend the full directory, or t10fs cannot read what it wrote"
fi
n5=$($T10 ls "$PACK" '[1,5]' 2>/dev/null | grep -c '.')
if [ "$n5" = "513" ]; then
	ok "and all 513 entries of the directory TOPS-10 extended are still listable"
else
	bad "the directory TOPS-10 extended lists $n5 entries, not 513"
fi

# ---------------------------------------------- our checker, after DEC allocated
head_ "t10fs check, on a pack TOPS-10 has now allocated in"
$T10 check "$PACK" > "$LOG/check.txt" 2>&1
tail -1 "$LOG/check.txt"
grep -qi 'no problems\|0 problems\|clean' "$LOG/check.txt" &&
	ok "check is clean after the monitor's own allocations" ||
	bad "check is unhappy -- read $LOG/check.txt"

# ------------------------------------------- DIRECT's numbers against t10fs's
#
# TWO IMPLEMENTATIONS, SAME WORDS, SAME ANSWER.  DIRECT's size column is the
# WRITTEN size in blocks -- ceil(RIBSIZ words / 128) -- not the allocation, which
# is why the numbers here are a few blocks under what t10fs calls "blocks".  That
# distinction is the point: if this project had confused size with allocation,
# every line of this comparison would be off by exactly one cluster.
#
head_ "DIRECT's idea of every file's size vs t10fs's"
# clean_ first -- see its comment; without it nothing here matches at all.  Three
# letter extension spelled out rather than {3} because not every awk enables
# interval expressions by default.
clean_ "$LOG/write.log" |
	awk '/^[A-Z0-9]+ +[A-Z][A-Z][A-Z] +[0-9]+ +</ {print $1"."$2, $3}' |
	sort -u > "$LOG/direct.sizes"
$T10 ls -l "$PACK" '[1,4]' |
	awk '{n=$1; w=$2+0; if (n ~ /\./) print n, int((w+127)/128)}' |
	sort -u > "$LOG/t10fs.sizes"

if [ ! -s "$LOG/direct.sizes" ]; then
	bad "could not parse any sizes out of DIRECT's output"
else
	nd=0
	miss=0
	while read -r name blocks; do
		mine=$(awk -v n="$name" '$1==n{print $2}' "$LOG/t10fs.sizes")
		if [ -z "$mine" ]; then
			continue # a file DIRECT saw in another directory
		fi
		nd=$((nd + 1))
		[ "$mine" = "$blocks" ] || {
			miss=$((miss + 1))
			echo "        $name: DIRECT says $blocks, t10fs says $mine"
		}
	done < "$LOG/direct.sizes"
	[ "$nd" -ge 8 ] || bad "only $nd files cross-checked against DIRECT -- parse problem?"
	[ "$miss" -eq 0 ] && [ "$nd" -ge 8 ] &&
		ok "$nd files: DIRECT's block count equals ceil(t10fs words / 128) for every one"
	[ "$miss" -gt 0 ] && bad "$miss files where DIRECT and t10fs disagree about size"
fi

# ---------------------------------------------------------------- boot 2
head_ "boot 2: cold start -- did any of it actually reach the platter?"
BOOTDIR=$DIR PROVE_PHASE=persist sh tests/with-timeout.sh "$CAP" \
	expect tests/prove.exp > "$LOG/persist.log" 2>&1
rc=$?
[ "$rc" -eq 124 ] && echo "  NOTE: the persist boot hit the ${CAP}s cap and was killed"
echo "  (log: $LOG/persist.log)"

grep -q '### persistence phase finished' "$LOG/persist.log" &&
	ok "the persistence phase ran to completion" ||
	bad "the persistence phase did not finish -- see $LOG/persist.log"

clean_ "$LOG/persist.log" > "$LOG/persist.txt"
grep -q '^PROOF *TXT' "$LOG/persist.txt" &&
	grep -q '^PROOF *EXE' "$LOG/persist.txt" &&
	ok "both files TOPS-10 wrote are still there after a halt and a cold boot" ||
	bad "a file TOPS-10 wrote did not survive the reboot"

# THE TWO GROWN DIRECTORIES, ACROSS A COLD BOOT.  A directory that changed size
# is the case where an in-core answer and an on-platter one can differ, so both
# get asked again after the machine was halted: one grown by us, one by DEC.
grep -q '^GROWN *TXT' "$LOG/persist.txt" &&
	ok "the entry TOPS-10 made in the directory t10fs grew survived the reboot" ||
	bad "the entry in the grown directory did not survive the reboot"
grep -q '^DECGRW *TXT' "$LOG/persist.txt" &&
	ok "the entry TOPS-10 made in the directory IT grew survived the reboot" ||
	bad "the entry in the directory TOPS-10 extended did not survive the reboot"

clean_ "$LOG/persist.log" | awk '/DSKRAT on the structure/{c=1} c' > "$LOG/dskrat3.txt"
dskrat_verdict "post-reboot DSKRAT" "$LOG/dskrat3.txt" "$UNOWNED"

echo
echo "prove: $pass passed, $fail failed"
[ "$fail" -eq 0 ] || exit 1
