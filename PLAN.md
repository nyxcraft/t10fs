# t10fs — plan

A host-side toolkit for the **TOPS-10 disk file structure**, in the shape of
[`s5fs`](https://github.com/nyxcraft/s5fs): one dependency-free C99 binary,
git-style subcommands, one mutation path, an independent checker, and a
byte-fidelity correctness bar.

This is the planning document, written before any code. It records what has
already been **confirmed against a real disk image**, what is still assumption,
what the s5fs architecture gives us for free, and — most importantly — the two
places where TOPS-10 differs enough that copying s5fs would be a mistake.

---

## 1. The name

`t10fs`. Short prefix + `fs`, matching `s5fs`; `T10`/`T20` is the conventional
DEC shorthand, and the distinction matters because **TOPS-10 and TOPS-20 are
different filesystems**, not dialects of one — a sibling `t20fs` would be a
separate project, not a flag.

Note it is a coinage. DEC called this "the TOPS-10 file structure," and a
*structure* is specifically a named set of disk units (`DSKB:`). There is no
period short name to inherit, the way `s5fs` inherited one retroactively.

---

## 2. What is already confirmed

Not assumed — measured, from `~/tops10-in-a-box/t10.dsk` (the SIMH RP06 that
box boots).

| fact | evidence |
|---|---|
| Words are **36-bit** | max word value across sampled blocks is `777777777777` octal = 2³⁶−1 exactly |
| Stored **8 bytes per word, little-endian**, high 28 bits zero | every 8-byte group is 5 data bytes + 3 zero bytes; byte 4 always ≤ `0x0F` |
| Block = **128 words = 1024 bytes** | image is 315,187,200 bytes = 307,800 × 1024 |
| Geometry is RP06 | 307,800 = 810 cyl × 19 trk × 20 sec |
| **HOM block at block 1**, duplicate at block 10 | both decode to `'HOM   '`, `'DSKB0 '`, `'DSKB  '` |
| Structure name is `DSKB` | SIXBIT in the HOM block |
| Names are **SIXBIT, 6 chars**, name+ext word pairs | block 306: `'SYSDPY'`,`'EXE%5>'`; block 319: `'NETLDR'`,`'SFD" Q'` |
| Sub-file directories exist | `.SFD` extension present in directory data |

That is enough to write the word layer and a read-only structure dumper on day
one, with no further research.

---

## 3. What is still assumption

Everything below is from general knowledge of TOPS-10 and **must be verified
against monitor sources or documentation before a single field offset is
written**. This is the same discipline `pdp11fs.h` follows — it cites the 2.9BSD
headers each constant came from.

- **HOM block layout** — which word holds what. Only the SIXBIT identifiers and
  their positions are confirmed.
- **RIB** (Retrieval Information Block) — the inode analog. Layout, and the
  encoding of retrieval pointers (the block-map equivalent).
- **SAT** (Storage Allocation Table) — the free-space bitmap: where it lives,
  cluster granularity, how many SAT blocks.
- **MFD/UFD** — the `[1,1]` master directory and per-PPN user directories: entry
  format beyond the name/ext pair, and how PPNs are encoded.
- **SFD nesting** — how sub-file directories chain, and how deep.
- **Cluster size** and how it varies by structure.
- **Monitor version drift** — which of the above changed across 5.x/6.x/7.x.
  s5fs is release-agnostic because V7/2.8/2.9/2.10 share a format byte-for-byte;
  **do not assume TOPS-10 gives us that for free.** Establishing the span this
  covers is a research task, not a footnote.

**Do not write `t10fs.h` from this document.** Write it from sources, and cite
them per constant.

---

## 4. What ports over unchanged

Most of the value of s5fs is architecture, and it transfers:

- **Exactly one mutation path.** One writer core, one mutation engine, every
  front-end calling it. This is the rule that keeps front-ends from inventing
  subtly different filesystems.
- **An independent checker.** `fsck` sharing no logic with the writer is what
  makes "clean" evidence instead of a tautology. Non-negotiable — it caught real
  bugs in s5fs.
- **Structure/encoding split.** Field offsets in one header that knows nothing
  about encoding; encoding in one module that knows nothing about filesystems.
- **The test discipline.** Self-contained fixtures, `sh`+coreutils only, every
  mutating flow ending in a clean check, a regression test per bug **verified to
  fail against the code before the fix**, mutation testing for tests not tied to
  a bug, `make test-san` because an out-of-bounds read does not fault on a normal
  build, and a corruption fuzzer.
- **CI shape.** gcc + clang + macOS + sanitizers, `-Werror`, and the docs site.
- **Front-end families.** `ls/cat/get/put/cp/mv/rm`, a multi-mount shell, a
  manifest/verify pair, analysis tools.

Lift the `.clang-format`, the workflow files, `gh-pages/`, and `tests/fuzz.py`
essentially as-is.

---

## 5. What must be designed fresh

Three differences are deep enough that copying s5fs would produce something
wrong.

### 5.1 The word layer replaces the byte-order layer

`s5endian` works because s5fs is byte-addressed and only the *order* of bytes
varies. PDP-10 files are sequences of 36-bit words, which do not tile onto 8-bit
bytes. The bottom layer is therefore **word packing**, not byte order — a bigger
abstraction and the first thing to build.

Confirmed for this image: one word per 64-bit little-endian container. But other
packings exist in the wild (five 7-bit bytes plus a spare bit; "core dump"
format; 36 bits packed densely), and tape images differ from disk images. The
layer should be pluggable from the start, exactly as `s5_codec` is:

```c
typedef struct {
        const char *name;
        uint64_t (*get36)(const uint8_t *);
        void     (*put36)(uint8_t *, uint64_t);
        size_t   stride;        /* bytes consumed per word */
} t10_pack;
```

`uint64_t` throughout, masked to 36 bits. **Never a host integer laid over
image bytes** — the s5fs invariant, and it matters more here, not less.

SIXBIT decode/encode belongs one layer up, with the structure, not in the packer.

### 5.2 Free space is a bitmap, not a chained list

The SAT replaces the chained free list. This is **simpler and better**:

- No `alloc`/`bfree` LIFO cache, no chain blocks, no rotational interleave.
- Freeing a block no longer overwrites it with chain data — so the reason
  `scavenge` is so limited on s5fs *disappears*. Recovery of deleted files is
  genuinely more feasible here, and worth designing for rather than
  retro-fitting.
- The checker's job changes: compare a computed bitmap against the stored SAT,
  rather than walking a chain and proving a partition into three sets.

Do not port `allocator.md`'s design. Port its *documentation habit*.

### 5.3 Directories are a two-level PPN scheme, not a general tree

MFD (`[1,1]`) → UFD per PPN → optional SFD nesting. Consequences:

- No `namei` walking arbitrary depth; path resolution is `[p,pn]` plus a name,
  with SFDs as a bounded extension.
- The recursive-walker cycle guards that s5fs needed may be unnecessary — but
  **verify that before omitting them**. s5fs learned that the hard way: four
  commands segfaulted on a cyclic image, and `fsck -p` could *create* the cycle.
- File identity is `name.ext` in SIXBIT — 6+3 characters. The s5fs lesson
  applies directly: **refuse a name the format cannot represent; never
  truncate.** Silent truncation there produced duplicate directory entries on an
  image `fsck` called clean.
- No inode/RIB is shared the way a Unix inode is, so hard links have no direct
  analog. Check what `.SFD` and multiple directory entries actually imply before
  designing link counting.

---

## 6. The oracle

Better than s5fs had at the same stage.

`~/tops10-in-a-box` is a **running TOPS-10** under SIMH with a real 300 MB RP06
(`t10.dsk`). That gives all three levels of evidence s5fs defines:

1. **Byte-identical** — build a structure with `t10fs`, build the same one under
   the real monitor, `cmp`.
2. **Accepted by native tools** — let TOPS-10's own `DSKLST`/`CHKDSK` (or the
   period equivalent, to be confirmed) validate what we write, and let the
   monitor mount it.
3. **Self-consistent** — round-trips and a clean internal check.

The immediate win: level 3 and a read-only reader can be validated against a
real image *today*, before writing a single byte of writer code.

**Copyright:** the same rule as s5fs. The TOPS-10 distribution, the disk image,
and monitor sources are usable locally for validation and **must never be
committed**. `t10fs` is clean, original C. Fixtures are built by the test suite,
never copied out of the image.

---

## 7. Phasing

Each phase ends somewhere useful, and nothing is written before it can be
validated.

| phase | deliverable | validated by |
|---|---|---|
| **0** | repo, `.clang-format`, CI, docs site, `make test` skeleton | CI green on an empty suite |
| **1** | word-packing layer + SIXBIT | round-trip every word of `t10.dsk` byte-for-byte |
| **2** | structure constants from **sources**, cited per field | HOM block decodes to known values |
| **3** | read-only reader: HOM, SAT, MFD/UFD, RIB, file read | list and extract files from `t10.dsk`, compare against the same files read under the monitor |
| **4** | `t10fs check` — independent checker | clean on `t10.dsk`; flags injected corruption |
| **5** | analysis + `manifest`/`verify` + fuzzer | fuzz the reader under ASan/UBSan |
| **6** | writer core, then the mutation engine | every mutating flow ends `check` clean |
| **7** | front-ends: file commands, shell, tape/container formats | round-trips compare bytes |
| **8** | native-tool interop | the monitor mounts what we wrote |

Phases 1–5 are entirely read-only and carry no risk to the reference image.
**Work on a copy regardless.**

---

## 8. Scope boundaries (decide now, revisit never)

- **TOPS-10 only.** TOPS-20 is a different filesystem; if it is wanted, it is
  `t20fs`, a separate project. The user already has `tops20-oracle` for that
  world.
- **Disk structures**, not DECtape and not tape archive formats — those are
  front-ends to add later, not the core.
- **One structure per image** to begin with. Multi-unit structures (a structure
  spanning several drives) are a real TOPS-10 feature and a real complication;
  defer deliberately and say so.
- **The monitor version span is an open question** (§3), not an assumed "covers
  everything" the way s5fs legitimately claims.

---

## 9. First moves

1. `git init`; copy `.clang-format`, `.github/workflows/`, `gh-pages/`,
   `tests/fuzz.py` from `s5fs` and strip them to a skeleton.
2. Write the word layer (§5.1) and prove it: read all 307,800 blocks of a
   **copy** of `t10.dsk`, re-encode, and `cmp` against the original. If that is
   not byte-identical, nothing above it can be trusted.
3. Write a `dump` subcommand that prints a block as words, octal, and SIXBIT.
   It is the tool every later phase is debugged with.
4. *Then* go find the sources for §3, and only then write the structure header.

---

## 10. The lessons worth carrying, not just the code

From s5fs's review history — every one of these was a real bug, found late:

- **Refuse what the format cannot represent.** Never truncate a name, a path, or
  a count. Truncation produced duplicate entries, unreachable files, and a
  "clean" checker.
- **Bound every value that comes off the disk before using it as an index.** A
  count read from a record indexed a fixed array; a corrupt one walked off it.
- **One definition of any layout arithmetic.** The block-map ladder was
  open-coded in four readers and three had it wrong — silently corrupting every
  file past 8 MB while the checker stayed clean.
- **A tool that reports success while destroying data is worse than one that
  crashes.** `boot` printed a reassuring warning and overwrote the superblock.
- **Verify a test against the broken code**, or it is decoration. Three tests
  passed for the wrong reason: one vacuous on macOS, one misreading a sanitizer
  exit code, one baking in a timezone.
- **An out-of-bounds read does not fault on a normal build.** Sanitizers are not
  optional for a parser of untrusted input, and `abort_on_error` matters.
