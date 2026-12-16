#!/bin/sh
# measure.sh -- reproduce every row of on-disk-format §1 on ANY structure.
#
#   sh tests/measure.sh <t10fs> <image> [image ...]
#
# §1 of docs/on-disk-format.md is the CONFIRMED section: facts measured against a
# real structure rather than read out of a source.  Its own preamble warns that
# one image is evidence and not a specification, and for a long time every row in
# it had been measured against exactly one image.  That is the gap this closes.
#
# Each row here is the same measurement the document claims, re-run per image, so
# a second structure that disagreed would show up as a FAIL rather than as a
# footnote nobody checks.  The rows that are ABOUT the reference pack -- its name,
# its PPNs -- are deliberately not here: they are facts about one artifact and
# were never general claims.
#
# NOT part of `make test`: it needs real structures, which are not in this repo
# and never will be.
set -u
T10=$1
shift
# -p <packing> applies to every image that follows, so the same five measurements
# can be run against a KLH10 `dbd9` container as against a SIMH `le64` one.  That
# matters: a check that only ever runs on the packing it was written for cannot
# tell you the OTHER packing decodes a real structure.
PK=le64
if [ "${1:-}" = "-p" ]; then
	PK=$2
	shift 2
fi
# For the cross-packing round trip, go through something that is NOT this one.
ALT=le64
[ "$PK" = "le64" ] && ALT=core
[ $# -gt 0 ] || { echo "usage: measure.sh <t10fs> [-p packing] <image> [image ...]" >&2; exit 2; }

W=$(mktemp -d) || exit 2
trap 'rm -rf "$W"' EXIT
pass=0
fail=0
ok()  { pass=$((pass + 1)); echo "    ok    $*"; }
bad() { fail=$((fail + 1)); echo "    FAIL  $*"; }

for img in "$@"; do
	[ -f "$img" ] || { echo "no image at $img" >&2; exit 2; }
	echo
	echo "== $img"
	sz=$($T10 info -p "$PK" "$img" | awk '/^size/{print $2}')
	blocks=$($T10 info -p "$PK" "$img" | awk '/^blocks/{print $2}')
	str=$($T10 info -p "$PK" "$img" | awk '/^structure/{print $2}' | tr -d ,)
	# Bytes per block is a property of the PACKING, not a constant: 128 words is
	# 1024 bytes in le64 and 576 in dbd9.  Taken from the tool rather than
	# hardcoded, which is what let this run on both.
	bpb=$($T10 info -p "$PK" "$img" | awk '/^block  /{print $5}')

	# A block is 128 words.  Checkable on any image: the byte count has to be an
	# exact multiple of the packed block, and the block count the quotient.
	if [ -n "$bpb" ] && [ $((sz % bpb)) -eq 0 ] && [ $((sz / bpb)) -eq "$blocks" ]; then
		ok "$sz bytes = $blocks blocks of $bpb exactly ($PK)"
	else
		bad "$sz bytes is not $blocks whole $bpb-byte blocks"
	fi

	# A HOM block is at block 1, and word 0 is SIXBIT `HOM   `.  This is also the
	# container check: the octal only comes out right if the packed bytes are
	# unpacked into words the right way.
	w0=$($T10 dump -p "$PK" -z -w 0 -n 1 "$img" 1 | awk 'NR==2{print $2}')
	if [ "$w0" = "505755000000" ]; then
		ok "block 1 word 0 = 505755000000 = SIXBIT 'HOM   ' (so: $PK, and HOM at 1)"
	else
		bad "block 1 word 0 is $w0, not the SIXBIT for 'HOM   '"
	fi

	# Names are SIXBIT and six characters -- decoded with no heuristics, and the
	# structure name the HOM block carries has to be the one the tools report.
	# `sixbit -d` prints the word beside its decoding, `446353420000  |DSKB  |`,
	# so the text is what is between the bars -- not the whole line, which is
	# what this first tried and what made three good structures look wrong.
	nm=$($T10 sixbit -d "$($T10 dump -p "$PK" -z -w 4 -n 1 "$img" 1 | awk 'NR==2{print $2}')" 2>/dev/null |
		sed -n 's/.*|\(.*\)|.*/\1/p' | sed 's/ *$//')
	if [ -n "$str" ] && [ "$nm" = "$str" ]; then
		ok "HOMSNM decodes as SIXBIT to '$nm', which is the structure name"
	else
		bad "HOMSNM decoded to '$nm' but the structure is '$str'"
	fi

	# Words are 36 bits: nothing in the image sets the other 28.  The round trip
	# is the measurement -- `put` masks to 36 bits, so a container with high bits
	# set would come back different.  This is `make oracle`'s first check, per
	# image, and it is the slow one: two full copies of a 300 MB file.
	cp "$img" "$W/ref.dsk" || exit 1
	if $T10 repack -f -p "$PK" -P "$PK" "$W/ref.dsk" "$W/rt.dsk" >/dev/null 2>&1 &&
		cmp -s "$W/ref.dsk" "$W/rt.dsk"; then
		ok "every word re-encodes byte-for-byte: no container sets a bit above 36"
	else
		bad "the $PK round trip is not byte-identical"
	fi

	# ...and out through a DIFFERENT packing and back, which is the check that
	# catches a bit falling out of the 36 on the way: the two containers agree on
	# nothing except the words.
	if $T10 repack -f -p "$PK" -P "$ALT" "$W/ref.dsk" "$W/c.dsk" >/dev/null 2>&1 &&
		$T10 repack -f -p "$ALT" -P "$PK" "$W/c.dsk" "$W/b.dsk" >/dev/null 2>&1 &&
		cmp -s "$W/ref.dsk" "$W/b.dsk"; then
		ok "$PK -> $ALT -> $PK is byte-identical too"
	else
		bad "the cross-packing round trip through $ALT is not byte-identical"
	fi
	rm -f "$W"/*.dsk
done

echo
echo "measure: $pass passed, $fail failed, over $# structure(s)"
[ "$fail" -eq 0 ] || exit 1
