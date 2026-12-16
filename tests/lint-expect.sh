#!/bin/sh
# lint-expect.sh -- a PPN in a Tcl string is a COMMAND SUBSTITUTION.
#
# `puts "... [1,5] ..."` makes Tcl look for a command named `1,5`, and the
# emulator scripts here are full of PPNs.  This has cost two runs: the first was
# a `send`, the second a `puts` twenty-five minutes into a fifty-minute
# `make prove` -- and it died AFTER the steps it was reporting on had already
# passed, so the failure was in the reporting and looked like the feature.
#
# Neither is a syntax error, so `expect -n` cannot find them.  What does: strip
# every escaped bracket from the `puts` and `send` lines, and complain about any
# bracket left over.
#
#   sh tests/lint-expect.sh [file.exp ...]
set -u
cd "$(dirname "$0")/.." || exit 2
[ $# -gt 0 ] && set -- "$@" || set -- tests/*.exp

bad=0
for f in "$@"; do
	# grep -n keeps the line number; the two seds delete \[ and \] so that
	# whatever bracket remains is an unescaped one.
	out=$(grep -n 'puts "\|send "' "$f" |
		sed -e 's/\\\[//g' -e 's/\\\]//g' |
		grep '\[')
	if [ -n "$out" ]; then
		echo "$out" | sed "s|^|$f:|"
		bad=1
	fi
done

if [ $bad -ne 0 ]; then
	echo "lint: an unescaped [ in a Tcl string -- Tcl will run it as a command"
	echo "      write \\[1,5\\], or keep the PPN out of the string"
	exit 1
fi
echo "lint: $# expect scripts, every bracket in a Tcl string escaped"
