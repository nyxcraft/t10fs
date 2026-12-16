#!/bin/sh
# fragment.sh -- make a structure's free space non-contiguous, in place.
#
#   sh tests/fragment.sh <t10fs> <image>
#
# It ORs every SAT word with an alternating mask, so it MARKS clusters and never
# frees one: every file already on the structure stays exactly where it is, and
# what was a long run of free clusters becomes isolated singletons.  That is the
# shape a writer needs to be pushed into using extents, and past 84 of them, into
# chaining RIBs.
#
# DESTRUCTIVE, and only ever to be pointed at a copy.  It halves the free space
# it is given.
#
# Everything it needs it reads out of the structure with the tool under test --
# the HOM block for the geometry, SAT.SYS's own retrieval pointers for where the
# SAT blocks are -- so it does not assume the reference pack's layout.  The one
# thing it does assume is that SAT.SYS's first data pointer covers its own RIB's
# cluster and the rest are the SAT blocks, which is the rule both readers here
# and the monitor's own GTSRB follow.
set -u
T10=$1
IMG=$2

w() { $T10 dump -z -w "$2" -n 1 "$IMG" "$1" | awk 'NR==2{print $2}'; }

bpc=$(( 0$(w 1 17) ))
spu=$(( 0$(w 1 25) ))
satrib=$(( 0$(w 1 28) ))
nclu=$(( 0$(w 1 12) * 0$(w 1 13) / bpc ))
wps=$(( (nclu - 1) / spu / 36 + 1 ))

[ "$bpc" -gt 0 ] && [ "$spu" -gt 0 ] && [ "$satrib" -gt 0 ] || {
	echo "fragment.sh: $IMG does not look like a structure" >&2
	exit 2
}

# SAT.SYS's pointers: word 33 is the unit-change pointer, 34 covers the RIB's own
# cluster, and 35 onward are the SAT blocks, one per pointer.
i=0
while [ "$i" -lt "$spu" ]; do
	p=$(w "$satrib" $(( 35 + i )))
	clu=$(( 0$p & 077777 ))
	blk=$(( clu * bpc ))
	[ "$clu" -eq 0 ] && { echo "fragment.sh: SAT.SYS has fewer pointers than $spu SAT blocks" >&2; exit 2; }
	vals=""
	j=0
	while [ "$j" -lt "$wps" ]; do
		vals="$vals $(printf '%012o' $(( 0$(w "$blk" "$j") | 0525252525252 )))"
		j=$(( j + 1 ))
	done
	# shellcheck disable=SC2086
	$T10 poke "$IMG" "$blk:0" $vals >/dev/null || exit 1
	i=$(( i + 1 ))
done
echo "fragmented: $spu SAT block(s) of $wps words, free space is now alternating clusters"
