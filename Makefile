# t10fs -- host tools for the TOPS-10 disk file structure.
#
# Dependency-free: C99, POSIX, no libraries.  `make` builds bin/t10fs, `make
# test` runs the suite, `make test-san` runs it again under the sanitizers.
CC       ?= cc
CFLAGS   ?= -std=c99 -O2 -Wall -Wextra -pedantic
CPPFLAGS ?=

# 36-bit words in 8-byte containers make a 300 MB structure ordinary and a
# multi-unit one large, so 64-bit offsets are not optional even on a 32-bit host.
CPPFLAGS += -D_FILE_OFFSET_BITS=64

BIN := bin
SRC := src

BASE := t10fs.c cmd_dump.c cmd_pack.c cmd_word.c cmd_fs.c cmd_check.c cmd_manifest.c \
        cmd_write.c cmd_file.c cmd_mkfs.c cmd_shell.c cmd_tape.c cmd_saveset.c cmd_save.c util.c image.c structure.c write.c tape.c t10pack.c t10text.c
HDRS := $(SRC)/cmds.h $(SRC)/util.h $(SRC)/image.h $(SRC)/t10pack.h $(SRC)/t10text.h \
        $(SRC)/t10fs.h $(SRC)/structure.h $(SRC)/fsutil.h $(SRC)/write.h $(SRC)/tape.h $(SRC)/backup.h

OBJSRC := $(addprefix $(SRC)/, $(BASE))

all: $(BIN)/t10fs

$(BIN)/t10fs: $(OBJSRC) $(HDRS) | $(BIN)
	$(CC) $(CFLAGS) $(CPPFLAGS) -o $@ $(OBJSRC)

$(BIN):
	mkdir -p $(BIN)

#
# `make lint` -- the warning set the tree is actually clean under, plus the
# formatting rule.
#
# CI compiles with -Werror on `-Wall -Wextra -pedantic` and no more, because gcc,
# clang and macOS disagree about the rest and a build that fails on somebody
# else's compiler version is worse than a warning nobody sees.  This target is
# the local, larger set: the tree sits at ZERO under it, and the point of having
# it as a target is that it stays there.
#
# -Wconversion is the one that earns its place.  It found two implicit int-to-
# uint64_t conversions, both provably harmless, and the value is not those two --
# it is that the next one will be visible.
#
LINTFLAGS ?= -std=c99 -O2 -Wall -Wextra -pedantic -Wshadow -Wconversion \
             -Wsign-conversion -Wcast-qual -Wcast-align -Wstrict-prototypes \
             -Wmissing-prototypes -Wredundant-decls -Wundef -Wwrite-strings \
             -Wpointer-arith -Wformat=2 -Wswitch-enum -Wvla \
             -Wdeclaration-after-statement

lint: lint-format lint-expect
	@rc=0; for f in $(OBJSRC); do \
	   $(CC) $(LINTFLAGS) $(CPPFLAGS) -fsyntax-only $$f || rc=1; done; \
	 test $$rc -eq 0 && echo "lint: no warnings under $$(echo $(LINTFLAGS) | tr ' ' '\n' | grep -c '^-W') warning options"; \
	 exit $$rc

# THE FORMAT HALF IS SEPARATE BECAUSE IT IS THE HALF CI CAN RUN.  Whether a file
# is clang-format clean is a decision one pinned binary makes the same way
# everywhere; whether a compiler emits -Wconversion here depends on which
# compiler and which version, which is why the warning set above is local-only
# and CI keeps -Werror on the portable three.
#
# The rule being enforced is in .clang-format's own header: hand-aligned tables
# must be fenced with `clang-format off`, because the tool cannot see that a
# construct is a table and collapses the columns that ARE the documentation.
# The rule was written down and never checked, and three files had drifted.
# A PPN IN A TCL STRING IS A COMMAND SUBSTITUTION, and it is not a syntax error,
# so `expect -n` cannot find it.  See tests/lint-expect.sh for what it cost.
lint-expect:
	@sh tests/lint-expect.sh

CLANG_FORMAT ?= clang-format
lint-format:
	@command -v $(CLANG_FORMAT) >/dev/null 2>&1 || { \
	   echo "lint: no $(CLANG_FORMAT), skipping the format check"; exit 0; }
	@bad=; for f in $(OBJSRC) $(HDRS); do \
	   $(CLANG_FORMAT) --dry-run -Werror $$f >/dev/null 2>&1 || bad="$$bad $$f"; done; \
	 if [ -n "$$bad" ]; then \
	   echo "lint: not clang-format clean:$$bad"; \
	   echo "      fence hand-aligned tables with /* clang-format off */ ... on"; \
	   $(CLANG_FORMAT) --version; \
	   exit 1; \
	 fi; \
	 echo "lint: clang-format clean ($$($(CLANG_FORMAT) --version))"

test: $(BIN)/t10fs
	@sh tests/run.sh

# The suite again under AddressSanitizer + UBSan.  This is not belt and braces:
# the whole job of this code is parsing a file nobody here wrote, and an
# out-of-bounds READ does not fault on a normal build -- it returns whatever was
# next in memory and the test passes.  Only a sanitizer turns that into a
# failure.
#
# abort_on_error is the point of the options: by default ASan prints and exits
# 1, which a test asking "did it crash?" reads as an ordinary error return.
SANFLAGS := -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
test-san: $(OBJSRC) $(HDRS) | $(BIN)
	$(CC) $(SANFLAGS) $(CPPFLAGS) -o $(BIN)/t10fs-san $(OBJSRC)
	@T10=$(BIN)/t10fs-san \
	 ASAN_OPTIONS=detect_leaks=1:abort_on_error=1 \
	 UBSAN_OPTIONS=halt_on_error=1:abort_on_error=1 \
	 sh tests/run.sh

# Optional corruption fuzzer (needs python3).  NOT part of `make test` and CI
# does not run it -- the suite stays sh + coreutils.  Build sanitized first or a
# finding is invisible, for the reason above.
fuzz: $(OBJSRC) $(HDRS) | $(BIN)
	$(CC) $(SANFLAGS) $(CPPFLAGS) -o $(BIN)/t10fs-fuzz $(OBJSRC)
	@python3 tests/fuzz.py --bin $(BIN)/t10fs-fuzz --iters $(ITERS)

ITERS ?= 100

# The phase-1 acceptance test, against the real structure rather than a fixture:
# decode every word of a 300 MB image and re-encode it, and require the result
# to be byte-identical.  Needs the reference image, which is NOT in this repo
# and never will be -- point IMAGE at your own copy.
#
# It works on a copy.  repack opens its input read-only so the original is not
# at risk either way, but "work on a copy" is the rule for touching the
# reference structure and a target that quietly breaks it is not worth the
# convenience.
IMAGE ?= $(HOME)/tops10-in-a-box/t10.dsk

# A HARD CAP ON EVERY EXPECT RUN.  One of these ran for 41 hours under a
# `timeout 420` -- expect traps SIGTERM, so the cap was advisory, and the
# emulator it had spawned sat at 95%% of a core for two and a half days.
# tests/with-timeout.sh uses `timeout -k`, which follows up with SIGKILL, and
# each .exp traps SIGTERM to take its emulator with it.  Generous rather than
# tight: these legitimately take most of an hour on a loaded machine.
EXPECT_CAP ?= 5400
ORACLE_TMP ?= /tmp/t10fs-oracle
oracle: $(BIN)/t10fs
	@test -f "$(IMAGE)" || { echo "no image at $(IMAGE) -- set IMAGE=<path>"; exit 2; }
	@mkdir -p $(ORACLE_TMP)
	@echo "copying $(IMAGE) ..."
	@cp "$(IMAGE)" $(ORACLE_TMP)/ref.dsk
	@$(BIN)/t10fs info $(ORACLE_TMP)/ref.dsk
	@echo "repacking le64 -> le64 ..."
	@$(BIN)/t10fs repack -f $(ORACLE_TMP)/ref.dsk $(ORACLE_TMP)/rt.dsk
	@cmp $(ORACLE_TMP)/ref.dsk $(ORACLE_TMP)/rt.dsk && echo "IDENTICAL: the word layer round-trips the real structure"
	@echo "repacking le64 -> core -> le64 ..."
	@$(BIN)/t10fs repack -f -P core $(ORACLE_TMP)/ref.dsk $(ORACLE_TMP)/core.dsk
	@$(BIN)/t10fs repack -f -p core $(ORACLE_TMP)/core.dsk $(ORACLE_TMP)/back.dsk
	@cmp $(ORACLE_TMP)/ref.dsk $(ORACLE_TMP)/back.dsk && echo "IDENTICAL: cross-packing round trip"
	@echo
	@echo "reading the structure ..."
	@$(BIN)/t10fs free $(ORACLE_TMP)/ref.dsk
	@echo "directories: `$(BIN)/t10fs ls $(ORACLE_TMP)/ref.dsk | tr '\n' ' '`"
	@n=0; for p in `$(BIN)/t10fs ls $(ORACLE_TMP)/ref.dsk`; do \
	   c=`$(BIN)/t10fs ls $(ORACLE_TMP)/ref.dsk "$$p" | wc -l`; n=`expr $$n + $$c`; done; \
	 echo "files: $$n across all directories"; \
	 test "$$n" -gt 0 || { echo "no files found -- the structure read failed"; exit 1; }
	@echo
	@echo "fingerprinting it, and verifying that through a different packing ..."
	@$(BIN)/t10fs manifest $(ORACLE_TMP)/ref.dsk > $(ORACLE_TMP)/ref.mf
	@echo "manifest: `grep -vc '^\#' $(ORACLE_TMP)/ref.mf` files and directories"
	@$(BIN)/t10fs verify -p core $(ORACLE_TMP)/core.dsk $(ORACLE_TMP)/ref.mf
	@echo "IDENTICAL: the same structure, five bytes per word instead of eight"
	@rm -rf $(ORACLE_TMP)

# The level-1 acceptance test: boot TOPS-10 on a structure this wrote to, and
# let the monitor read it, copy it, and check it with DSKRAT.  Needs SIMH's
# `pdp10`, `expect`, and YOUR OWN bootable TOPS-10 image -- none of which is in
# this repo and none of which ever will be.  It works on a copy.
INTEROP_TMP ?= /tmp/t10fs-interop
interop: $(BIN)/t10fs
	@test -f "$(IMAGE)" || { echo "no image at $(IMAGE) -- set IMAGE=<path>"; exit 2; }
	@command -v pdp10 >/dev/null || { echo "no `pdp10` on PATH (SIMH)"; exit 2; }
	@command -v expect >/dev/null || { echo "no `expect` on PATH"; exit 2; }
	@rm -rf $(INTEROP_TMP) && mkdir -p $(INTEROP_TMP)
	@echo "copying $(IMAGE) ..."
	@cp "$(IMAGE)" $(INTEROP_TMP)/t10w.dsk
	@printf 'HELLO FROM T10FS.\r\nTHIS FILE WAS WRITTEN BY A HOST TOOL,\r\nNOT BY TOPS-10 ITSELF.\r\n' \
	  > $(INTEROP_TMP)/msg.txt
	@printf 'set tim y2k\nattach rp0 t10w.dsk\nboot rp0\n' > $(INTEROP_TMP)/boot.cfg
	$(BIN)/t10fs put -a $(INTEROP_TMP)/t10w.dsk '[1,2]TENFS.TXT' $(INTEROP_TMP)/msg.txt
	@# A file the monitor has to follow a RIB CHAIN to read.  fragment.sh ORs the
	@# SAT with an alternating mask -- marking clusters, never freeing one, so
	@# every file already there stays put -- which leaves the free space as
	@# isolated single clusters.  A RIB holds 84 data pointers, so the file has to
	@# need MORE than 84 of them; at 14000 lines it needs 106 and takes two RIBs.
	@#
	@# And then it CHECKS that, because the first version of this was one cluster
	@# short of chaining and would have gone on reporting that the monitor had
	@# followed a chain it never saw.  A test that quietly stops testing the thing
	@# is worse than no test.
	@sh tests/fragment.sh $(BIN)/t10fs $(INTEROP_TMP)/t10w.dsk
	@awk 'BEGIN{for(i=0;i<14000;i++)printf "CHAINED LINE %05d PADDING PADDING PADDING PAD.\n",i}' \
	  > $(INTEROP_TMP)/chain.txt
	$(BIN)/t10fs put -a $(INTEROP_TMP)/t10w.dsk '[1,2]CHAIN.TXT' $(INTEROP_TMP)/chain.txt
	@crb=`$(BIN)/t10fs ls -l $(INTEROP_TMP)/t10w.dsk '[1,2]' | grep '^CHAIN\.TXT' \
	      | sed 's/.*RIB //' | awk '{print $$1}'`; \
	 x=`$(BIN)/t10fs dump -z -w 28 -n 1 $(INTEROP_TMP)/t10w.dsk $$crb | awk 'NR==2{print $$2}'`; \
	 test "$$x" != "000000000000" || { echo "CHAIN.TXT did not chain: RIBXRA is zero"; exit 1; }; \
	 echo "CHAIN.TXT spans two RIBs: RIBXRA = $$x"
	$(BIN)/t10fs mkdir $(INTEROP_TMP)/t10w.dsk '[27,100]'
	$(BIN)/t10fs put -a $(INTEROP_TMP)/t10w.dsk '[27,100]INDIR.TXT' $(INTEROP_TMP)/msg.txt
	$(BIN)/t10fs check $(INTEROP_TMP)/t10w.dsk | tail -1
	@BOOTDIR=$(INTEROP_TMP) sh tests/with-timeout.sh $(EXPECT_CAP) expect tests/interop.exp
	@echo
	@echo "reading back the copy the MONITOR made, with our own reader:"
	@$(BIN)/t10fs cat $(INTEROP_TMP)/t10w.dsk '[1,2]TENFS.TXT'  > $(INTEROP_TMP)/ours.txt
	@$(BIN)/t10fs cat $(INTEROP_TMP)/t10w.dsk '[1,2]TENFS2.TXT' > $(INTEROP_TMP)/theirs.txt
	@cmp $(INTEROP_TMP)/ours.txt $(INTEROP_TMP)/theirs.txt \
	  && echo "IDENTICAL: the monitor's copy of our file matches our file"
	@$(BIN)/t10fs cat $(INTEROP_TMP)/t10w.dsk '[1,2]CHAIN2.TXT' > $(INTEROP_TMP)/chain2.txt
	@cmp $(INTEROP_TMP)/chain.txt $(INTEROP_TMP)/chain2.txt \
	  && echo "IDENTICAL: ...and its copy of the CHAINED one, block for block"
	@$(BIN)/t10fs check $(INTEROP_TMP)/t10w.dsk | tail -1
	@rm -rf $(INTEROP_TMP)

# Build a pack from nothing and boot it.  Needs your own TOPS-10 image to take
# a monitor and a boot area from -- this project has neither and never will.
#
#   IMAGE   a pack that already boots, to copy from
#   BOOT_OUT  where to write the new one
#
# Every step is a t10fs command; there is no hidden surgery.  `mkboot` copies a
# boot area rather than building one, because a bootstrap is a program and this
# has no way to write one.
# SYSTEM.EXE is the monitor and SYSTEM.CMD its configuration; INITIA is the
# first job it starts and LOGIN is how you would then get in.
#
# The protection matters as much as the files do.  A job runs as [2,5], and a
# file written with PRVFIL -- 057, owner everything, project read, world nothing
# -- is one [2,5] may not read, so the monitor answers `?Lookup error 2`,
# protection failure, and stops.  281 of the 295 files in [1,4] on the reference
# pack carry 055 instead: readable by everybody.  SYSTEM.EXE is one of the few
# that does not need to be, because BOOT reads it without asking the file
# system, and it keeps 057 there and here.
# THREE TIERS, and the default is the one you can actually use.
#
#   BOOT_MIN   the monitor, its configuration, the first job and LOGIN.  Enough
#              to reach a command prompt on the console and run something.
#   BOOT_USE   the everyday programs.  A TOPS-10 with no PIP and no DIRECT boots
#              and is not usable; these are about a thousand blocks out of three
#              hundred thousand, so there is no reason to leave them out.
#   BOOT_OPR   the GALAXY operator set.  Adding it makes the boot SILENT -- see
#              below for the chain of things each one then wants -- but TTY.INI
#              hands the console to OPR, so monitor commands typed at it go to
#              OPR instead.  Right for a machine with real terminals on it,
#              wrong for one person at an emulator.
#
# The chain BOOT_OPR pulls in, each link found by a boot naming it out loud:
#   INITIA      wants SYS:SYSJOB.INI and SYS:TTY.INI, and logs out without them
#   SYSJOB.INI  starts FILDAE, ACTDAE, DAEMON, QUASAR and MIC
#   TTY.INI     makes the CTY a GALAXY operator console, which wants OPR
#   OPR         GETSEGs SYS:GLXLIB, the run-time every GALAXY program shares
#               -- `? GLXINI - Unable to obtain run-time system` is that GETSEG
#               failing, and GLXINI.MAC's OTSNAM==SIXBIT /GLXLIB/ names it
#   SYSTEM.CMD  runs OPSER
#
BOOT_MIN ?= SYSTEM.CMD INITIA.EXE LOGIN.EXE
# COMPIL.EXE is not optional the way the rest of this line is.  COPY, TYPE,
# EXECUTE, COMPILE, LOAD and DEBUG are not built into the monitor: it recognises
# them and hands the whole line to SYS:COMPIL, so without that file every one of
# them answers `?COMPIL.SAV not found` -- which is what a pack without it does,
# and how this was found.  COPY.EXE being present is necessary and not sufficient.
BOOT_USE ?= PIP.EXE DIRECT.EXE COPY.EXE COMPIL.EXE SYSTAT.EXE LOGOUT.EXE HELP.EXE \
            FILCOM.EXE TECO.EXE DSKRAT.EXE
BOOT_OPR ?= SYSJOB.INI TTY.INI GLXLIB.EXE OPSER.EXE OPR.EXE FILDAE.EXE ACTDAE.EXE \
            DAEMON.EXE QUASAR.EXE MIC.EXE
BOOT_FILES ?= $(BOOT_MIN) $(BOOT_USE)
BOOT_PROT ?= 055
BOOT_OUT ?= /tmp/t10fs-bootable/boot.dsk
BOOT_TMP := $(dir $(BOOT_OUT))
bootable: $(BIN)/t10fs
	@test -f "$(IMAGE)" || { echo "no image at $(IMAGE) -- set IMAGE=<path>"; exit 2; }
	@mkdir -p $(BOOT_TMP)
	$(BIN)/t10fs mkfs -f -S -b 307800 -s DSKB -U DSKB0 $(BOOT_OUT)
	@# No `mkdir [1,4]` here: mkfs makes the SYS UFD itself now, along with
	@# HOME.SYS, SAT.SYS, BADBLK.SYS and SWAP.SYS, the way REFRESH does.
	$(BIN)/t10fs get -f "$(IMAGE)" '[1,4]SYSTEM.EXE' $(BOOT_TMP)/SYSTEM.EXE
	$(BIN)/t10fs put $(BOOT_OUT) '[1,4]SYSTEM.EXE' $(BOOT_TMP)/SYSTEM.EXE
	@for f in $(BOOT_FILES); do \
	   $(BIN)/t10fs get -f "$(IMAGE)" "[1,4]$$f" $(BOOT_TMP)/$$f >/dev/null && \
	   $(BIN)/t10fs put -m $(BOOT_PROT) $(BOOT_OUT) "[1,4]$$f" $(BOOT_TMP)/$$f; done
	$(BIN)/t10fs mkboot $(BOOT_OUT) "$(IMAGE)"
	$(BIN)/t10fs check $(BOOT_OUT) | tail -1
	@# READ BACK EVERY FILE AND COMPARE IT TO WHAT WENT IN.  The staging copies
	@# are still here, so this is a byte-exact round trip through the writer, the
	@# allocator and the reader on the actual delivered pack rather than on a test
	@# fixture -- and it is the one proof in this target that needs no emulator.
	@# It is not circular with `check`: check reads the bookkeeping and asks
	@# whether it is self-consistent, this reads the DATA and asks whether it is
	@# the same data.  A pointer chain that is beautifully consistent and off by a
	@# cluster passes check and fails here.
	@n=0; for f in SYSTEM.EXE $(BOOT_FILES); do \
	   $(BIN)/t10fs get -f $(BOOT_OUT) "[1,4]$$f" $(BOOT_TMP)/rt.$$f >/dev/null || exit 1; \
	   cmp -s $(BOOT_TMP)/$$f $(BOOT_TMP)/rt.$$f || { echo "ROUND TRIP FAILED: $$f"; exit 1; }; \
	   n=$$((n+1)); rm -f $(BOOT_TMP)/rt.$$f; done; \
	   echo "round trip: $$n/$$n files read back byte-identical to what was written"
	@# TWO DIRECTORIES SET UP FOR THE EMULATOR TO GRADE OUR DIRECTORY GROWTH.
	@# A skeleton UFD is one cluster -- ten blocks, of which eight hold entries,
	@# so 512 files fill it exactly.
	@#
	@#   [1,2] gets 520, so t10fs HAS GROWN IT, and the monitor is then asked to
	@#         create files there.  TOPS-10 writing a directory entry into a
	@#         block our growth added is the thing being tested; DSKRAT walking
	@#         the two-pointer allocation afterwards is the check on it.
	@#   [1,5] gets exactly 512, so it is full and UNGROWN.  The monitor is asked
	@#         to create a file there too, which leaves TOPS-10 to extend the
	@#         directory ITSELF -- and then our reader and our checker have to
	@#         cope with a directory grown by DEC rather than by us.  That is the
	@#         one way to find out whether the convention here matches theirs.
	@printf 'grown here by t10fs\n' > $(BOOT_TMP)fill.txt
	@i=1; while [ $$i -le 520 ]; do \
	   $(BIN)/t10fs put -a -m $(BOOT_PROT) $(BOOT_OUT) "[1,2]G$$i.TXT" $(BOOT_TMP)fill.txt \
	     >/dev/null || exit 1; i=$$((i+1)); done; \
	   echo "[1,2]: 520 files -- 8 more than the 512 a one-cluster UFD holds, so it grew"
	@i=1; while [ $$i -le 512 ]; do \
	   $(BIN)/t10fs put -a -m $(BOOT_PROT) $(BOOT_OUT) "[1,5]A$$i.TXT" $(BOOT_TMP)fill.txt \
	     >/dev/null || exit 1; i=$$((i+1)); done; \
	   echo "[1,5]: 512 files -- exactly full and never grown, left for the monitor"
	@$(BIN)/t10fs check $(BOOT_OUT) | tail -1
	@# The files copied out of IMAGE on the way in are staging, not output.
	@rm -f $(addprefix $(BOOT_TMP),SYSTEM.EXE $(BOOT_MIN) $(BOOT_USE) $(BOOT_OPR))
	@printf 'set tim y2k\nattach rp0 %s\nboot rp0\n' "$(notdir $(BOOT_OUT))" > $(BOOT_TMP)boot.cfg
	@echo "built $(BOOT_OUT)"
	@echo "boot it with:  cd $(patsubst %/,%,$(BOOT_TMP)) && pdp10 boot.cfg"

# ...and start it, if SIMH and expect are here.  The monitor LOADS AND RUNS:
# BOOT reads SYSTEM.EXE out of the filesystem this built, and TOPS-10 gets
# through its whole startup dialogue before stopping at
#
#   % Insufficient swapping space allocated
#
# because a created structure has no SWAP.SYS.  The target reports how far it
# got rather than asserting it came up, since it does not come all the way up.
boot-test: bootable
	@command -v pdp10 >/dev/null || { echo "no `pdp10` on PATH (SIMH)"; exit 2; }
	@command -v expect >/dev/null || { echo "no `expect` on PATH"; exit 2; }
	@printf 'set tim y2k\nattach rp0 %s\nboot rp0\n' "$(notdir $(BOOT_OUT))" > $(BOOT_TMP)/boot.cfg
	@BOOTDIR=$(BOOT_TMP) sh tests/with-timeout.sh $(EXPECT_CAP) expect tests/bootable.exp

# EVIDENCE, rather than one more boot.  `boot-test` shows the pack comes up;
# this asks DEC's own software whether the pack is CORRECT, and asserts on the
# answer.  Two boots, and between them a byte-for-byte comparison of files the
# monitor allocated and wrote against the DEC originals they were copied from.
# See tests/prove.sh for what each check is worth.  Budget most of an hour.
PROVE_LOG ?= $(BOOT_TMP)prove
prove: bootable
	@command -v pdp10 >/dev/null  || { echo "no pdp10 on PATH (SIMH)"; exit 2; }
	@command -v expect >/dev/null || { echo "no expect on PATH"; exit 2; }
	@sh tests/prove.sh $(BIN)/t10fs $(BOOT_OUT) "$(IMAGE)" $(PROVE_LOG)

clean:
	rm -rf $(BIN)

.PHONY: all clean lint lint-format test test-san fuzz oracle interop bootable boot-test prove
