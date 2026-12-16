#!/bin/sh
# fields.sh -- hold t10fs.h's status markers to account against the code.
#
#   sh tests/fields.sh
#
# The header marks every transcribed field:
#
#     [v]  read in the source AND seen to decode correctly on a real structure
#     [s]  read in the source, not yet exercised against a real structure
#
# Those are claims about EVIDENCE, and evidence has a prerequisite: a field no
# line of code ever reads cannot have been seen to decode correctly on anything.
# So the one thing this can check mechanically is the contrapositive -- a [v]
# with no reader is wrong, whatever else is true -- and that is what it fails on.
#
# It cannot check the converse.  A field WITH a reader is not thereby verified;
# `make oracle` against a real image is what earns [v], and this has no way to
# know whether that was ever run.  So an [s] that is now read is reported as a
# CANDIDATE and nothing more.  Promoting one is a judgement a person makes after
# looking at what the reader does with it, not something a grep is entitled to.
#
# NOT part of `make test`: python3, for the same reason version-diff.sh uses it.
set -u
HDR=${1:-src/t10fs.h}

python3 - "$HDR" <<'EOF'
import glob, re, sys

hdr = sys.argv[1]

# Parse the header into (symbol, marker).  A #define's comment routinely runs on
# past the line the name is on -- the continuation lines are indented to the
# comment column -- so the marker is taken as the FIRST [v]/[s] appearing at or
# after the #define and before the next one.  Doing it per-line instead loses
# every multi-line field, which is most of the interesting ones.
text = open(hdr).read().splitlines()
defs = []
for i, line in enumerate(text):
    m = re.match(r"#define (T10_[A-Z0-9_]+)", line)
    if not m:
        continue
    mark, alias = None, None
    for j in range(i, len(text)):
        if j > i and re.match(r"#define T10_", text[j]):
            break
        # [v==HOM_SAT] -- the same word under the name the code actually uses.
        # COMMOD.MAC defines both spellings, so the transcription carries both,
        # but only one of them can be the one with a reader.  Naming the other
        # is what makes the claim checkable instead of a shrug.
        f = re.search(r"\[([vs])(?:==([A-Z0-9_]+))?\]", text[j])
        if f:
            mark, alias = f.group(1), f.group(2)
            break
    defs.append((m.group(1), mark, alias))

# Where each one is actually read.  The header itself does not count -- a field
# defined in terms of another field is bookkeeping, not use -- and neither does a
# line that is only the definition.
srcs = [p for p in glob.glob("src/*.c") + glob.glob("src/*.h") if not p.endswith("t10fs.h")]
srcs += glob.glob("tests/*.sh") + glob.glob("tests/*.py")
body = {p: open(p, errors="replace").read() for p in srcs}

def readers(sym):
    pat = re.compile(r"\b%s\b" % sym)
    return sorted({p.split("/")[-1] for p, t in body.items() if pat.search(t)})


use = {sym: readers(sym) for sym, _, _ in defs}

unread_v, read_s, unread_s, bad_alias, aliased = [], [], [], [], []
for sym, mark, alias in defs:
    if alias:
        # The claim is "SYM is the name with the reader".  Check that it IS one,
        # so a rename cannot quietly turn this marker back into a shrug.
        target = alias if alias.startswith("T10_") else "T10_" + alias
        (aliased if readers(target) else bad_alias).append((sym, target))
        continue
    if not use[sym]:
        (unread_v if mark == "v" else unread_s).append(sym)
    elif mark == "s":
        read_s.append((sym, use[sym]))

print("%d transcribed symbols in %s" % (len(defs), hdr))
print("  %d marked [v], %d marked [s], %d alias of another name, %d unmarked"
      % (sum(1 for _, m, a in defs if m == "v" and not a),
         sum(1 for _, m, a in defs if m == "s" and not a),
         sum(1 for _, _, a in defs if a),
         sum(1 for _, m, _ in defs if m is None)))
print("  %d are read somewhere outside the header" % sum(1 for s in use if use[s]))

if bad_alias:
    print("\nCLAIMS TO BE AN ALIAS OF A SYMBOL NOTHING READS -- so the evidence it\n"
          "borrows does not exist either:")
    for s, t in bad_alias:
        print("    %-16s says it is %s" % (s, t))

if unread_v:
    print("\nMARKED [v] BUT NOTHING READS THEM -- the marker claims evidence that\n"
          "cannot exist.  Wire them up, mark them [s], or name the symbol the\n"
          "code uses instead with [v==SYM]:")
    for s in unread_v:
        print("    %s" % s)

if aliased:
    print("\nTranscribed under two names, and the reader is on the other one:")
    for s, t in aliased:
        print("    %-16s -> %s" % (s, t))

if read_s:
    print("\nMarked [s] and now read -- CANDIDATES for [v] if `make oracle` has\n"
          "exercised the path.  Promotion is a judgement, not a grep:")
    for s, w in read_s:
        print("    %-16s %s" % (s, " ".join(w)))

if unread_s:
    print("\nMarked [s] and read by nothing, which is consistent -- transcribed\n"
          "for completeness and honestly labelled:")
    print("    " + "\n    ".join(", ".join(unread_s[i:i + 4])
                                 for i in range(0, len(unread_s), 4)))

wrong = len(unread_v) + len(bad_alias)
print("\n%d symbol(s) whose marker overstates the evidence" % wrong)
sys.exit(1 if wrong else 0)
EOF
