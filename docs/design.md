# Design

The architecture, the invariants, and what is deliberately not here.

Most of what this project inherits from [`s5fs`](https://github.com/nyxcraft/s5fs)
is not code — it is a small number of rules that were each learned by shipping
the bug they prevent. They transfer to a 36-bit machine unchanged. The code that
does *not* transfer is described in [word packing](word-packing.md) and
[on-disk format](on-disk-format.md).

## The layers

```
        front ends       info  dump  packings  repack  sixbit  poke   ls  cat  get  free
                            \     \      |        /       /      /       \   |   /    /
        structure                        |                                structure.c
                                         |                     HOM, RIB chain, retrieval
                                         |                     pointers, directories, SAT
                                         |                        (offsets from t10fs.h)
                                          \                        /
        blocks                                image.c
                                     an image is N blocks of W words
                                                 |
        words                        t10pack.c        t10text.c
                              36 bits <-> bytes     words <-> characters
```

Each layer knows nothing about the one above it, and one specific thing about
the one below:

- **`t10pack`** turns bytes into 36-bit words and back. It knows about
  containers and strides. It has never heard of TOPS-10.
- **`t10text`** turns a word into characters and back. It is *not* part of
  `t10pack`, because SIXBIT is an interpretation of a word's contents, not a way
  of storing one. Mixing them is how a reader ends up unable to dump a word it
  cannot interpret.
- **`image`** is the only code in the tree that touches a file descriptor. Above
  it, bytes stop existing: everything receives `uint64_t` words.
- **`structure.c`** turns blocks of words into a structure, files and
  directories. It is read-only, and it takes every field offset from `t10fs.h` --
  which invents none of them: each is transcribed from the monitor source with
  the symbol it came from named in the comment. See [sources](sources.md).

## The invariants

These are not style preferences. Each one is a bug that has already been paid
for once.

### 1. Never lay a host integer over image bytes

Every word enters through `get()` and leaves through `put()`, masked to 36 bits.
A `uint64_t` carrying a word always has its top 28 bits clear. There is no
`struct` overlaid on a buffer anywhere in this tree and there will not be one.

This matters more on a 36-bit machine than on a 16-bit one, not less: there is
no host integer type that *is* the machine's word, so the temptation to "just
use `uint64_t`" is constant and quietly wrong at the boundary.

It is also observable, which is what makes it a rule rather than an aspiration:
an image whose containers are full of ones reads as `777777777777` and repacks
with the other 28 bits cleared. The suite asserts exactly that.

### 2. Refuse what the format cannot represent

Never truncate a name, a path, a count, or a value. `t10_sixbit_pack` refuses a
seven-character name rather than storing six of it; `parse_word` refuses a value
wider than 36 bits rather than masking it; `poke` refuses a run that would fall
off the end of the image rather than writing the part that fits.

The s5fs version of this lesson: silently truncating a name to what the format
could hold produced two directory entries that looked distinct, were not, left
files unreachable, and the checker called the image clean.

Case folding is the same rule wearing a different hat. SIXBIT has no lowercase,
so `t10_sixbit_pack` refuses it and `t10_sixbit_pack_folded` upcases — two
functions rather than a flag, so the call site records that a transformation was
intended.

### 3. Bound every value before it is used as an index

A count that comes off a disk, or off a command line, is untrusted. `image.c`
bounds every block number before it becomes an offset; `cmd_dump` clamps a word
window to the block; `cmd_poke` bounds the entire run *before* writing any of
it, so a run that would overflow changes nothing rather than half of what was
asked.

The s5fs version: a count read from a record indexed a fixed array and walked
off it. It was invisible on a normal build, because an out-of-bounds read does
not fault — it returns whatever was next in memory and the test passes. Which is
why `make test-san` is not optional here.

### 4. One definition of any layout arithmetic

`t10_pack_bytes()` is the only place that converts a word count to a byte count.
`t10_rib_ptrs()` is the only place that decodes a retrieval pointer.

Addressing is where this rule earns its keep, because a TOPS-10 structure names
a block **three different ways** and they are not interchangeable:

| encoding | where it appears | conversion |
|---|---|---|
| cluster within a unit | retrieval pointers | `t10_clu_block()` — the unit comes from the preceding unit-change pointer |
| compressed file pointer | directory entries | `t10_cup_block()` — quotient by super-clusters-per-unit is the *unit*, remainder scales by a different constant |
| packed unit + cluster | `RIBXRA` | `t10_xra_block()` — a 4-bit unit field and a 23-bit cluster, not a block |
| a block on unit 0 | `HOMSAT`, `HOMMFD` | `t10_sys_block()` |

Four encodings, four functions, and a `t10_loc` (unit + block) everywhere else,
so a bare number cannot be passed where a packed one belongs. Every one of those
confusions is invisible on a single-unit structure — which is to say, invisible
until the day it is not.

Each conversion was taken from the monitor's own code, not from `COMMOD.MAC`'s
comments, because on this subject they disagree: the comments describe a
structure-wide block number and a cumulative per-unit address table, and the code
does neither. See [sources §8](sources.md).

Not because any of it is complicated, but because in s5fs the block-map ladder
was open-coded in four readers, three had it wrong, and the result was silent
corruption of every file past 8 MB while the checker stayed clean.

### 5. A tool that reports success while destroying data is worse than one that crashes

`repack` refuses when its input and output are the same file, and refuses to
overwrite an existing output without `-f`. `poke` prints every word it changes,
old and new, and `-n` shows the change without making it.

The s5fs version: `boot` printed a reassuring warning and overwrote the
superblock.

### 6. A test that has never failed is not evidence

Every check in the suite has a mutant in `tests/mutants.sh` that kills it: the
code is broken on purpose, sixteen ways, and a *specific named check* must fail
for each. A mutant the suite survives is a finding — it means that check is
decoration.

This is not theoretical: every round of it has found something. Two checks were
passing for the wrong reason and two mutants turned out to be equivalent; all
four are written up in [validation](validation.md), and the equivalent ones are
recorded in `mutants.sh` so the next person does not rediscover them.

The s5fs version: three tests passed for the wrong reason — one vacuous on
macOS, one misreading a sanitizer's exit code, one baking in a timezone.

### 7. Write nothing above a layer that has not been validated

For two phases there was no structure header in this repo — not a draft, not a
commented-out sketch of the HOM block — because a plausible-looking `t10fs.h`
written from recollection is worse than no header at all: the next person cannot
tell which constants were checked.

`src/t10fs.h` exists now, and it keeps the same rule in a different form. Every
constant names the monitor symbol it was transcribed from, offsets are written in
octal because the source writes them in octal (so a line can be checked against
the source without converting anything), and each carries a marker:

```
#define T10_HOM_MFD 0046 /* HOMMFD  the MFD, [1,1].UFD                    [v] */
#define T10_HOM_PUF 0045 /* HOMPUF  the PRINTR UFD                        [s] */
```

`[v]` means read in the source **and** seen to decode correctly on a real
structure; `[s]` means read in the source only. A `[s]` field is not a worse
transcription — it is a worse *understanding*, and a reader should not lean on
one. This is the same distinction `t10fs packings` prints for the packings.

## The rules that are not in force yet

Two of the inherited rules describe code that does not exist. They are recorded
now so that they are constraints on the design rather than retrofits:

- **Exactly one mutation path.** When a writer exists, one core owns the
  allocator and the directory writers, one engine owns every high-level
  operation, and every front end calls it. A front end must not be able to
  invent a subtly different filesystem. `poke` is not an exception to this: it
  writes *words*, knows nothing about the structure, and will never grow a
  notion of a file.

  **In force since phase 6.** `src/write.c` is that path: `t10_image_write_block`
  has callers only there, and `t10fs put` and `t10fs del` parse arguments and
  hand over. A third front end that wants to make a file calls `t10_wr_put`.

- **An independent checker** — this one is now in force rather than in reserve.
  `src/cmd_check.c` does not include `structure.h` and calls nothing in it; it
  re-derives every layout decision from `t10fs.h` and the word layer. The job
  differs from s5fs's because the SAT is a bitmap: checking means holding a
  computed allocation against the stored one, rather than proving a chain
  partitions the disk into three sets. The independence is the part that carries
  over, and it earned itself immediately — see [the roadmap](roadmap.md).

  The rule has a visible edge now that there is a second file-level command:
  `src/fsutil.h` holds the naming and unit-opening helpers `cmd_fs.c` and
  `cmd_manifest.c` share, so that a path out of a manifest is a path back into
  `cat`. `cmd_check.c` does not include it, and must not. The saving would be
  real and the cost would be the only thing the checker is for.

  It also has a limit, established by measurement rather than argument. Both the
  reader and the checker derive the SAT geometry from the same monitor routine,
  and both inherited the same missing bound from it; the fuzzer found that, not
  the second implementation. A second reading catches a wrong reading. It cannot
  catch something the source does not say.

## Out of scope, decided now

- **TOPS-10 only.** TOPS-20 is a different filesystem. If it is wanted it is
  `t20fs`, a separate project, not a flag.
- **Disk structures**, not DECtape and not tape archive formats. Those are front
  ends to add later, not the core. (The `core` packing exists because the
  *packing* seam should be plural from the start, not because tape support is
  being smuggled in.)
- **One structure per image** to begin with. Multi-unit structures — a structure
  spanning several drives — are a real TOPS-10 feature and a real complication,
  deferred deliberately.
- **Geometry.** No cylinder/track/sector table, no unit types. Reading needs only
  "how many blocks", which is the file size. Geometry is needed to *create* a
  structure, and when it arrives it belongs in its own module with a citation per
  constant.
- **A claimed monitor-version span.** s5fs can legitimately say "V7, 2.8, 2.9 and
  2.10 share this format byte-for-byte". Nothing here has established the
  equivalent for TOPS-10 5.x/6.x/7.x, so nothing here claims it.
