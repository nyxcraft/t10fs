#!/bin/sh
# version-diff.sh -- check t10fs.h's version-span claim against the archive.
#
#   sh tests/version-diff.sh [path-to-a-TOPS-10-image]
#
# NOT part of `make test`, and it never will be: it needs the network, and the
# suite is sh plus coreutils and nothing else.  It is here so that the claim in
# t10fs.h -- that every on-disk word offset this project transcribes is the same
# in COMMOD.MAC from 1977 to 1989 -- is something a reader can re-run rather than
# something they have to take on trust.
#
# It closes a pleasing loop.  The 7.04 source is not downloaded: it is read OFF
# THE DISK with this project's own tools, out of [10,7,MON]COMMOD.MAC on the
# structure whose format it describes.  The older three come from Tim Shoppa's
# archive at pdp-10.trailing-edge.com, which is also where the transcription's
# citations point.
#
#   1977-03-22  dec-10-omona-u-mc9   6.03   (3/1977: MIC, ANF, FILDAE)
#   1978-09-21  de-10-omona-v-mc9    6.03A  (11/1978: KS10 support)
#   1985-11-13  BB-X140B             7.03
#   1989-11-29  BB-JR93K-BB          7.04   -- read off the disk
#
# 5.x is NOT in the archive; that 1977 file is the oldest COMMOD.MAC in it.  And
# 5.x is the era in which this structure was still moving: the disk service was
# rewritten in 5.01 and 5.02, and sub-file directories only arrived in 5.06.  So
# "nothing here claims 5.x" is a statement about what changed, not a formality.
set -u
T10=${T10:-bin/t10fs}
IMAGE=${1:-$HOME/tops10-in-a-box/t10.dsk}
W=$(mktemp -d) || exit 2
trap 'rm -rf "$W"' EXIT

base=http://pdp-10.trailing-edge.com
get() { # get <path> <out>
	curl -sf "$base/$1.html" |
		sed -e 's/<[^>]*>//g' -e 's/&lt;/</g;s/&gt;/>/g;s/&amp;/\&/g' > "$2" || {
		echo "version-diff: cannot fetch $1" >&2
		exit 2
	}
}

if [ -f "$IMAGE" ]; then
	$T10 cat "$IMAGE" '[10,7,MON]COMMOD.MAC' > "$W/1989.mac" || exit 2
	echo "1989 (7.04): read off $IMAGE with $T10"
else
	get 'bb-jr93k-bb/01/10,7/mon/commod.mac' "$W/1989.mac"
	echo "1989 (7.04): fetched (no image at $IMAGE)"
fi
get 'dec-10-omona-u-mc9/01/commod.mac' "$W/1977.mac"
get 'de-10-omona-v-mc9/01/commod.mac' "$W/1978.mac"
get 'tops10_703_distr_bb-x140b-sb/01/10,7/703mon/commod.mac' "$W/1985.mac"

# The comparison is python3, not awk, and not because awk could not do it: the
# first version of this WAS awk, its extraction silently matched nothing, and it
# reported "0 disagreeing" over four files of dashes.  A check that passes because
# it tested nothing is the failure this project keeps writing down, so the
# comparison is now in the language where it is legible.
#
# python3 is allowed here for the same reason tests/fuzz.py is: neither is part of
# `make test`, which stays sh plus coreutils.
python3 - "$W" src/t10fs.h <<'EOF'
import re, sys

W, hdr = sys.argv[1], sys.argv[2]
vers = ["1977", "1978", "1985", "1989"]


def defs(path):
    """Every definition, in all three forms COMMOD uses, first one winning:

        RIBSTS==17                    the 1977 and 1978 sources
        RIBSTS==:17                   7.03 and 7.04
        ND MFDPRV,555000              a MONGEN default, patchable at build time
        XP BLKSIZ,^D128               a parameter
        IFNDEF PRVFIL,<PRVFIL==057>   how 6.03 spells a MONGEN default
        HOMUN1=50                     a single = -- redefinable, same offset

    Each of those forms was added because leaving it out produced a WRONG ANSWER
    that looked like a right one.  Without ND, MFDPRV came back "not defined in
    any version".  Without IFNDEF, six protection defaults came back "added after
    1977" when 6.03 defines all six with the same values.  Neither was visible
    from reading the code; both came from checking a surprising result by hand."""
    d = {}
    pats = (
        r"\s*([A-Z0-9$.%]+)==?:?\s*([^\s;>]+)",
        r"\s*(?:ND|XP)\s+([A-Z0-9$.%]+),\s*([^\s;>]+)",
        r"\s*IFNDEF\s+[A-Z0-9$.%]+,\s*<(?:XP\s+)?([A-Z0-9$.%]+)[,=]=?:?\s*([^\s;>]+)",
    )
    for line in open(path, errors="replace"):
        for pat in pats:
            m = re.match(pat, line)
            if m:
                d.setdefault(m.group(1), m.group(2).replace("!", ""))
                break
    return d


D = {v: defs("%s/%s.mac" % (W, v)) for v in vers}
for v in vers:
    if len(D[v]) < 100:
        sys.exit("version-diff: only %d definitions in %s -- extraction failed"
                 % (len(D[v]), v))

# THE SYMBOL LIST COMES OUT OF t10fs.h ITSELF, not from a list kept beside it.
# Every #define there cites its monitor symbol as the first word of the comment --
# `/* HOMNAM  SIXBIT "HOM" */` -- which is a convention the header holds to for
# exactly this kind of reason.  So this compares what the transcription actually
# claims, and grows when the transcription does.
syms = sorted(set(re.findall(r"/\* ([A-Z][A-Z0-9.$]{2,7})  ", open(hdr).read())))

# THE TWO KNOWN CHANGES, so that this asserts "nothing changed but these" rather
# than always failing.  Both are MONGEN protection DEFAULTS rather than layout,
# both moved between 6.03 and 6.03A, and this project carries the later pair --
# which is the one the pack it validates against was refreshed with.
expected = {
    "SYRDPR": ("555000", "355000"),  # non-privileged SYS: files: HOME.SYS, SAT.SYS
    "SYNRPR": ("557000", "357000"),  # privileged ones: SWAP.SYS, BADBLK.SYS, CRASH
}

bad = added = known = 0
for s in syms:
    val = [D[v].get(s) for v in vers]
    seen = {x for x in val if x is not None}
    if len(seen) > 1:
        if s in expected and val[0] == expected[s][0] and val[1:] == [expected[s][1]] * 3:
            print("  changed  %-8s %s in 6.03, %s from 6.03A on -- known, and we "
                  "carry the later one" % (s, val[0], val[1]))
            known += 1
            continue
        print("  DIFFERS  %-8s %s" % (s, "  ".join(
            "%s=%s" % (v, x or "-") for v, x in zip(vers, val))))
        bad += 1
    elif val[0] is None and seen:
        print("  added    %-8s absent in 1977, %s from 1978 on" % (s, sorted(seen)[0]))
        added += 1
    elif not seen:
        print("  MISSING  %-8s not defined in any version -- check t10fs.h" % s)
        bad += 1

print("%d symbols compared across COMMOD.MAC of 6.03, 6.03A, 7.03 and 7.04:\n"
      "  %d identical in all four, %d changed as documented, %d added after 6.03, "
      "%d UNEXPECTED" % (len(syms), len(syms) - known - added - bad, known, added, bad))
sys.exit(1 if bad else 0)
EOF
