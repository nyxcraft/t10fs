#!/bin/sh
# with-timeout.sh -- run a command under a HARD wall-clock cap.
#
#   sh tests/with-timeout.sh <seconds> <command> [args...]
#
# Exits 124 if the cap was hit, otherwise the command's own status.
#
# WHY THIS EXISTS.  An expect script driving SIMH here ran for FORTY-ONE HOURS
# with `timeout 420` on it, and its emulator sat at 95% of a core the whole time.
# Two separate things were wrong and both are worth knowing:
#
#   1. expect TRAPS SIGTERM.  Plain `timeout N` sends TERM and then waits
#      forever for a process that has decided not to die.  The cap silently
#      becomes advisory.  `timeout -k` follows up with SIGKILL, which nothing
#      can trap, and is the only form that actually guarantees anything.
#
#   2. KILLING expect DOES NOT KILL THE EMULATOR.  The spawned process is a
#      GRANDCHILD; timeout signals its direct child only, so a killed expect
#      leaves SIMH reparented to init and still spinning.  That is the half this
#      script cannot fix, and the .exp files do it themselves: each traps
#      SIGTERM and kills its spawn before exiting.  Between the two, the
#      ordinary path -- TERM at the cap -- cleans up completely, and only an
#      expect wedged badly enough to ignore TERM leaves anything behind.
#
# macOS has no timeout(1); coreutils installs it as gtimeout.  With neither, the
# command runs UNCAPPED and says so, because silently dropping the cap is how
# the forty-one hours happened in the first place.
set -u
[ $# -ge 2 ] || { echo "usage: with-timeout.sh <seconds> <command> [args...]" >&2; exit 2; }
secs=$1
shift

# -k 30: TERM at the cap, then KILL thirty seconds later if it is still there.
if command -v timeout >/dev/null 2>&1; then
	timeout -k 30 "$secs" "$@"
elif command -v gtimeout >/dev/null 2>&1; then
	gtimeout -k 30 "$secs" "$@"
else
	echo "with-timeout: no timeout(1) or gtimeout(1) -- running UNCAPPED" >&2
	"$@"
fi
rc=$?
[ "$rc" -eq 124 ] && echo "with-timeout: killed after ${secs}s" >&2
exit "$rc"
