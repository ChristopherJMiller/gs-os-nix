# The on-target compiler (L5)

L5 is the 65816 turning Nix text into the bytecode it runs, with no host in
the loop: the last thing between the VM and M3 (an expression typed at the
IIgs evaluates with zero host involvement). Until now `tools/nbc` on the host
has compiled every program, as a test fixture only (D7). This page is the
design, written before the code.

## What it is

**A port of `nbc`, in C (D33, Chris's choice).** The same four stages,
compiled by ORCA/C into code banks of their own, as the VM is:

| Stage | Host source | Target | Gate: diffed against the host, stage by stage |
|---|---|---|---|
| 1. lexer | rnix 0.14.0 `tokenizer.rs` (566 lines) | `lex.c` | every token: kind, start, length |
| 2a. parser | rnix `parser.rs` (834) | `parse.c` | rnix's syntax tree: every node and token, in preorder |
| 2b. lowering | rnix's typed accessors (`ast/*.rs`) and `front.rs` (1,116) | `lower.c` | the AST, as an S-expression both sides print |
| 3. compiler and image | `compiler.rs` (1,220) and `nbc.rs` (294) | `compile.c` | the `.nbc` image, byte for byte |
| 4. M3 | -- | `repl.c` | a typed line evaluates and the VM prints it |

**The oracle is `nbc`**, rnix and all: D7's exit. An image the target writes
must be the one `nbc` writes for the same source, byte for byte, so every
corpus test and fixture is a test of the compiler without a single new
expected answer -- and every result the scoreboard already holds stays the
judge of what the bytecode means. Where rnix differs from Nix's own parser,
the port follows rnix; such a difference is a bug in the oracle, reported
there, not fixed here first.

**Stage 2 builds rnix's tree, then lowers it** (revised 2026-10-28, before
its code: the first plan merged the parser into the lowering, building
`ast::Expr` nodes directly). `front.rs` does not read a parse; it reads
rnix's syntax tree through rnix's typed accessors -- "the first child node
that casts to an expression", "the first token of this kind" -- and those
accessors are what decide what an error-free but odd tree means: a `(` whose
closing token is whatever followed the expression, a path with whitespace
inside its interpolation. Merging would mean re-deriving each accessor's
answer for every such tree by hand; building the same tree and porting the
accessors over it is mechanical, and each half has a diff of its own.

## Where it runs

In the VM's binary, before `load()`: the source text goes in, an image comes
out in the image bank, and the VM runs it as it runs `nbc`'s today.
A2min gives each stage a mode: `--lex` and `--ast` dump a stage's output for
the differential scripts, `--compile` writes the image back to a host file,
and `--run-nix` compiles a `.nix` on the target and runs it, the result
printed as `--run-nbc` prints one. The source arrives in its own bank, as
the image does now.

**Memory.** The source text (up to 64 KB) and the parser's arena and the
compiler's tables are banks the VM does not use yet, at the top of a2min's
1 MB, so code keeps filling banks upward from 4 as omf2bin places it (and
skips them, as it skips 5 and 7; `bank-gate` checks no symbol lands in one).
The AST is an arena, reset per compilation: nothing is collected, because
nothing in it outlives the compilation. The parser recurses as the grammar
nests; the C stack's 19 KB (D31) bounds that, and it is `E_NOMEM` past it,
as nesting is in the VM.

**Imports** are resolved at compile time, as `nbc` resolves them: the
imported file is read (through GS/OS, GSOS.md) and compiled into the same
image, one chunk per file however many sites import it. `derivation.nix` is
embedded as `nbc` embeds it, as its source text.

**Errors.** Input `nbc` refuses, the target refuses: a parse error is
`E_PARSE`, by name; anything `nbc` reports as unsupported is `E_UNSUP`.
`nbc` reads its input as UTF-8 and refuses a file that is not; so does the
target. Positions are line and column as `nbc` counts them (rnix's byte
offsets, lines from `\n`, columns in characters).

## Stage 1: the lexer

A token-for-token port of rnix 0.14.0's tokenizer: its context stack
(string bodies, interpolations with their brace counts, paths), its path,
search-path and URI heuristics, numbers, operators, keywords, comments and
whitespace as tokens, and its error tokens. rnix steps by Unicode
character, not byte, in three places the port must too: whitespace is
Unicode `White_Space` (`char::is_whitespace`: U+0009-000D, 0020, 0085,
00A0, 1680, 2000-200A, 2028, 2029, 202F, 205F, 3000), an error token is one
whole character, and `chars().nth(1)` is the second character.

The gate (`scripts/front-diff.py`, `checks.front`, `just front-diff`): `nbc
--tokens` prints rnix's token stream for a file; `a2min --lex` prints the
target's; they must be identical for every `.nix` in the corpus and the
fixtures, for `derivation.nix`, and for a fuzzer's mutations of them -- the
inputs nobody writes on purpose, where a port goes wrong. Its self-test
plants four real ways a port goes wrong (NBSP not whitespace, a `//` in a
path, an unknown character taken as one byte, `''$` ending an indented
string) and each must be caught.

**Done** (2026-10-28): `lex.c`, 6 KB of code in bank 9. All 721 `.nix`
files in the repository give rnix's tokens exactly, and 100,000 mutants
(five seeds) do too; every plant is caught. Measured, ~534 cycles a byte (143
instructions: a few calls a byte, `at()` and `next()`, each with ORCA/C's
32-bit pointer arithmetic), after a start-up of 7,001 cycles:
`derivation.nix`'s 1,954 bytes in 1.27M cycles, under half a second at 2.8
MHz. Bank 0 +42: the lexer's four statics and `vm_entry`'s mode test (+40
cycles a run). Not yet the parser's: the token stream is pulled one token at
a time, so stage 2 needs no buffer of them.

## Stage 2a: the parser

A function-for-function port of rnix 0.14.0's `parser.rs` over rowan's
builder (a stack of finished children, a stack of open parents, checkpoints
that open a parent at a child count): the same nodes, tokens and trivia in
the same places -- rnix's token buffer and trivia buffer included, and its
`{` lookahead, which reads straight from the lexer after whatever the buffer
holds. **One deliberate difference:** rnix recovers from an error and
parses on, and nbc refuses anything with an error, so the tree after one
never matters; the port stops at the first, `E_PARSE`, having taken the same
steps up to it -- so the two agree on whether there is an error at all, and
on the whole tree when there is not. Error nodes are never built.

The gate: `nbc --cst` prints rnix's tree in preorder (depth, kind, start,
length a line) or refuses; `a2min --cst` the VM's. The fuzzer adds, to the
mutants, a generator of Nix that reaches the grammar's corners -- every
operator, pipes, legacy `let`, the contextual `or`, `__curPos`, interpolated
paths, the lookahead's six patterns, patterns bound twice -- with trivia at
token boundaries; 37% of what it writes parses, against 32% of mutants.
Five planted parser bugs must be caught (`-` right-associative, `{ a ? 1 }`
taken for a set, a checkpoint that leaves its trivia outside, `a b or c` not
`((a (b or)) c)`, a pattern bound twice accepted).

**Done** (2026-10-28): `parse.c`, ~7 KB of code in bank 9. All 721 files
give rnix's tree on the first run, and 100,000 mutants and generated
programs over five seeds; every plant caught (the double bind only once the
generator wrote such patterns: nothing in the corpus does). Lexing and
parsing together, ~1,430-1,640 cycles a byte: `derivation.nix` in 2.8M
cycles, about a second at 2.8 MHz. Bank 0 +16, the parser's eight statics;
its token sets are code, not tables, and the dispatch to each stage is in
"front" too (`front_run`), so that a stage costs `vm_entry` nothing.

**How deep it nests**, measured: 511 `let`s or `else if`s -- rnix's own limit
of 512 levels of `parse_expr`, which the port keeps -- and 1,022 nested
lists, where rnix has none (the dump's walk stack ends it). But only **80**
parentheses or lambda bodies: an expression nested through all fourteen
precedence levels costs ~240 bytes of C stack a level, and the C stack ends
it (`E_NOMEM`) where rnix goes on to 511. Precedence climbing -- one
function for the binary operators instead of fourteen -- would cut that
several-fold; the diff would hold it to rnix's trees.

## Stage 2b: the lowering

`front.rs` and the rnix accessors it calls, over the tree stage 2a builds:
`Expr` nodes as `ast.rs` defines them, in an arena in the front end's banks
that lives for one compilation. What the port has to carry over exactly:

- **The accessors' answers.** `nth(parent, n)` -- the n-th child *node*
  that casts to the wanted kind (`Expr` covers 24 node kinds, `NODE_ERROR`
  and `NODE_ROOT` among them); `token_u` -- the first child token of a
  kind. Every `None` they can give is a refusal `front.rs` names.
- **Strings**: `normalized_parts`, rnix's two passes over an indented
  string (the least indentation of any line, a first line of spaces
  dropped, a last line of spaces dropped) and `unescape`, with every quirk
  of both -- `''\x` and a lone `'` included.
- **Positions**: `pos()` is the line, and the column in characters, of a
  node's first byte. `front.rs` counts from the start of the file each
  time; the port keeps a table of line starts, built once a file.
- **Numbers**: an integer literal past `i64` is refused; a float literal is
  `f_strtod`'s double (correctly rounded, as Rust's parse is) and refused
  where Nix says "invalid float": infinite, or below 2^-1022 but for the
  exact decimal comparison with the midpoint under it that `float_literal`
  makes.
- **Imports**: `import ./f.nix` reads the file then and there (through
  GS/OS on the target: `gsos_import`, every link resolved as `canonicalize`
  resolves them, a directory's `default.nix`) and lowers it into an `Import`
  node keyed by its canonical path; a file that is not there, not a file or
  not UTF-8 is the `import` primop, applied at run time, as nbc compiles it.
  The importer's tree stays while the imported file's is built after it
  (`parse_file_at`, `cst_mark`), and its source after the importer's in the
  source bank. The dump prints the key relative to the compiled file's
  directory, `..` and all, so that a host path and a GS/OS pathname
  compare; `a2min --ast` mounts the host's root at `/h` and names the file
  `/h` and its real path, so every import the host can reach, it can.

**One rnix bug** the port does not copy: its parser can leave whitespace
inside a path node -- `./a ${b}`, where `peek()` skipped the space before
the interpolation -- and its own `extract_path_parts` then panics on the
whitespace token (nbc exits 101). Nix rejects the input. nbc is changed to
refuse such a tree by name before calling `parts()`, and the target
refuses it the same way.

The gate: `nbc --ast` prints the lowered `Expr` as an S-expression -- a node
a parenthesis, names and string parts quoted with every byte outside
printable ASCII, `"` and `\` as `\xNN`, positions as `L:C` -- and
`a2min --ast` the target's, through a printer of its own. They must be
equal, or both refuse. Six planted lowering bugs must be caught (an indented
string keeping a space too many, a merged `rec` set's `inherit` left an
`inherit`, a column in bytes, a float under the midpoint taken, an import
that cannot be read refused, a directory import without its
`default.nix`); the generator writes the floats at Nix's edges for them.

**Done** (2026-10-28): `lower.c`, ~33 KB of code in bank 9, the AST in an
arena in banks 1 and 2 (the nursery and the stage, which nothing uses
before the image runs), the compiler's scratch and import chain in its own scratch bank
(code now stops below it). All 721 files give nbc's AST on the first run
that had imports -- 695 before them, the other 26 all importing -- and
60,000 mutants and generated programs over three seeds, of which nbc lowers
about 30%. Lexing, parsing and lowering `derivation.nix`: 5.1M cycles, the
lowering 2.3M of them, about 1.8 s at 2.8 MHz. Bank 0 +29, the lowering's
statics. Lowering recurses as the AST nests, ~55 bytes of C stack a level:
`else if` chains, `let` chains and lists now end at ~320, where the parser
alone went to 511 and 1,022 (lambdas and parentheses still end at the
parser's 80).

## Stage 3: the compiler

`compiler.rs` and the image writer `nbc.rs` over the AST: the same chunks,
in the same order, with the same constants and the same code, written as
the same image, byte for byte. What has to carry over exactly:

- **Chunk order.** A chunk is claimed when its first use is compiled -- a
  thunk's before its body, an import's before the file, the `builtins`
  set's and each primop's lambda the first time they are named -- and the
  image lists chunks in that order, so the port compiles in the same order,
  case for case, `strict` and `lazy` and `binding` as nbc does.
- **Constants**, per chunk, deduplicated by value -- a string is not a path
  of the same text -- in first-use order.
- **The peephole**: a RETURN right after a CALL makes it a TAIL_CALL.
- **Names**: scopes as nbc's, lexical first, then `true`/`false`/`null`,
  then -- a `with` in scope -- a run-time lookup with the global as its
  fallback, then the globals, `__NAME`, `builtins` itself. A closed thunk
  (an import, the `builtins` set) is compiled with no scopes around it.
- **The tables**: the primops (name, id, arity), the unqualified globals,
  every name in Nix 2.34.9's `builtins`, the value builtins. In C they are
  string literals in code -- a static array would be bank 0's -- generated
  from `opcodes.rs` into `nbc_tables.h` by `scripts/gen-nbc-tables.py`,
  which `checks.nbc-opcodes` runs with `--check` (and `--selftest`, a drift
  planted in each source). An entry is a length byte, the name and a NUL,
  so that a lookup steps over an entry without scanning it.
- **Sorting**: a set's names by bytes, stably, as Rust's `sort_by` sorts.
- **`derivation`**: `derivation.nix`'s text, embedded (in `nbc_tables.h`
  too), lexed, parsed and lowered the first time a program names it -- a
  newline before it, as Nix embeds it, so its positions are a line on --
  then compiled as an import keyed `<nix/derivation-internal.nix>`. The
  lowering is re-entered for it (`lower_text`), its tree after the trees
  built, its AST after the arena's, as nbc lowers it mid-compile.
- **Positions**: the files and (file, line, column) triples
  `unsafeGetAttrPos` reads, a file named by the fixture convention, its path
  from the compiled file's directory (`strip_prefix`, a component at a
  time) or its name alone.

Memory: the chunks' code in the scratch bank in 32-byte blocks, a block's number and
30 bytes (GS/OS's path work there is over once the lowering has read every
import); the chunk table, 512 entries of 32 bytes, so that an index is a
shift, the constants, scopes, maps and positions in the AST's arena; the
compiler's registers in the top 256 bytes of its scratch bank, above the import
chain, so they cost bank 0 nothing. The image is written into the image bank,
where the VM loads one; `a2min --compile <vm> <in.nix> <out.nbc>` writes
it to a host file.

The gate: `front-diff --stage compile` compiles every file with `nbc -o`
and `a2min --compile` and compares the images byte for byte, or both must
refuse. The fuzzer's generated programs are closed for it -- a `let`, a
`with { }`, lambdas, `with builtins;` or formals around them -- since the
compiler refuses a free variable as nbc does, and draw on the names the
compiler resolves specially (`builtins.NAME`, `derivation`, `__findFile`,
a self-reference). Ten planted compiler bugs must be caught: a CALL before
a RETURN left a CALL, a name sorted after its extensions, the `builtins`
set unsorted, a number constant not shared, a float lazy without a thunk, a
binding that names itself copied, positions for a set Nix builds without
them, an imported file's positions named for its importer, `derivation.nix`
without its newline, a `with`'s miss on `builtins` without the fallback.

**Done** (2026-10-28): `compile.c`, ~25 KB of code in bank 10 (segment
`compile`; bank 9 is the front end's). Every file nbc compiles, 720 of the
723, gives nbc's image byte for byte, and the three it refuses the target
refuses too; so do the 20,000 mutants and generated programs `checks.front`
makes, 4,901 of which nbc compiles, and 5,000 more on another seed (1,262). End to end -- lexed, parsed, lowered,
compiled and written -- `derivation.nix` alone is 3.6M cycles (1.3 s at
2.8 MHz), a derivation fixture 17.1M (6.1 s), a `with builtins;` file of
1.9 KB 14.9M, the 35 KB `eval-okay-big-constants` 29.6M. That last but one
was 26.6M as first written: `A2MIN_PROFILE` put 29% of it in scanning the
tables (an entry's length now leads it), 2.5% in `~CUMUL2` indexing a
22-byte chunk entry (now 32, a shift), and the rest in the `builtins` set
looking up each primop it had just walked past (now handed its entry) and
the linear constant search (a key a constant, compared first). Bank 0 +1,
its alignment; a 32-bit product in the image writer had linked `~UMUL4`
(111 bytes) before it was taken out. The compiler recurses as the AST
nests: lists end at 220 levels, where the lowering went to 333; every
other shape still ends at the parser's or the lowering's limit.

**Found on the way**, in stage 2a: the parser told `__curPos` from an
identifier by reading `SRC_BASE`, the compiled file's bytes, where an
imported file's token is in its own text -- `__curPos` in an imported file
was a variable. It reads the lexer's text now (`lex_text`), and
`eval-okay-import-curpos` imports one.

## Stage 4: M3

An expression typed at the IIgs evaluates with no host involvement. Three
steps, each with a gate of its own, so that the host leaves the loop a piece
at a time:

**4a. Compile and run in one run** (`a2min --run-nix`, `FRONT_RUN`). The
front end compiles the source into the image bank and `vm_entry` goes on to load
and run the image as it would nbc's: everything the compiler used is the
VM's again -- banks 1 and 2 (the arena) are an empty nursery and stage, bank
7 (the code) a primop's scratch, banks 12 to 15 the compiler's alone. The
host still supplies the source, and prints the result from the heap. A
literal import is read through GS/OS: a2min mounts the host's root at `/h`
beside the test's own mount -- its GS/OS now holds several, a pathname
taking the longest prefix that is one -- and where a test has no GS/OS at
all (`refuse-gsos-*`), neither does the compiler, which then compiles an
import as the primop, as it would on a machine without one. The gate is
the scoreboard with `--on-target`: every test compiled by the VM, no nbc
and no image on the host, under the same ratchet (`checks.scoreboard-target`,
`just scoreboard-target`), and the fixtures again under GC stress.

**4a done** (2026-10-28): 644 / 655 with every test compiled on the target,
as with nbc's images, and the 289 fixtures under GC stress. The first run
said 642: the two `refuse-gsos-*` fixtures that read a file found the `/h`
mount a2min had added for the compiler and answered `E_FILE` where a
machine with no GS/OS answers `E_GSOS`, which is why `/h` now goes only
where a GS/OS is. `vm_entry` +1 byte (its test is `!mode || front_run()`
now); the benchmarks the same to the cycle.

**4b. The printer** (`print.c`). The result as `nix-instantiate --eval
--strict` prints it, which is a2min's printer, which every `.exp` has been
held to: an integer in decimal, a float as `%g` (`f_g`), a string quoted as
Nix quotes it, a path raw, `[ ... ]` and `{ name = value; }` with a list or
set printed before as `«repeated»`, a name quoted unless it is an
identifier, a lambda `<LAMBDA>`, `<PRIMOP>` or `<PRIMOP-APP>` by its chunk's
kind; an error `error: E_NAME`, and its message where a2min prints one. It
reads every object where it lives -- in place, or across the bus with
`card_read_at`, so it takes no view and the window ring never turns -- and
runs no bytecode, so nothing moves under it. It is iterative, its open lists
and sets a stack in the compiler's scratch bank, so nesting costs no C stack; the set of what it
has printed is a table in the scratch bank. Its text goes out through GS/OS
(`GetStdRefNum`, `Write`) to standard output, which a2min's GS/OS now has: a
console, there with no volume mounted too. The gate: with `A2MIN_PRINT=1`
the VM prints and a2min compares what it printed with its own printer's
text, byte for byte, a difference an error line of its own; every scoreboard
run in the flake sets it, in every mode, and so does `mutation-vm.sh`.

**4b done** (2026-10-28): `print.c`, 4.7 KB in bank 10 (segment `print`).
All 645 passing tests print the same on the target as on the host, with
nbc's images and with the target's, and every fixture under every mode
`mutation-vm.sh` runs -- GC stress, a full remembered set, mature
collections -- so the printer reads stressed heaps too. A new fixture,
`eval-okay-print-rules`, shows each rule in its answer, the host's: no test
had a «repeated» or a keyword as a name before. Ten planted printer bugs are
caught (an unescaped `${`, no «repeated», `if` left unquoted, a set's last
`;`, an INDIRECT printed as itself, a float as toJSON prints it, a lost
sign, a mature object read in place, a throw's message left out, a string
cut at its first block). The two printers' limits are now the same and
real: a value nested past 1,000 is `<DEEP>` (it was 64 on the host), a
count past `$4000` is not one only for a list or set (it was any object's,
a string's too); no passing test's answer had either. The VM pays bank 0
4 bytes, the call (`print_result` tests the flag itself: in `vm_entry` the
test cost 25), and each run 81 cycles for it.

**4c. A typed line** (`repl.c`). A prompt (`nix> `), a line read from
standard input through GS/OS (`GetStdRefNum`, `Read`) to a CR -- what the
IIgs's Return key sends -- or an LF, compiled as a file with no name (no
directory, so no positions, and an import is refused, as nbc refuses one with
nothing to resolve it against; a relative path is FIXTURE_PWD's, as
everywhere), run, printed, and the next -- each line its own evaluation, as
`nix-instantiate --eval --strict -E` is. `vm_entry` calls into the front end
(`front_entry`), which makes one run (`vm_once`, the old `vm_entry`) or, for
`FRONT_REPL`, one a line. a2min's standard input and output are the
console's: `a2min --repl <vm> [<input>]` writes the session as the VM wrote
it, and `just repl` is a terminal on the VM.

The gate (`scripts/repl-session.py`, `checks.repl`): a session of typed
lines -- every kind of value, the builtins, a derivation, errors, an empty
line, a stretch of CR line ends -- whose transcript must be the one the
host's answers make (`nix-instantiate --eval --strict -E` a line; for a line
Nix rejects too, the VM's error line, as for an eval-fail fixture). Its heavy
lines fill mature space across lines, so that a later line's mature
collection takes an earlier line's garbage (measured: one alone collects
nothing, the sixth of six collects mature space and answers right). That
needs 512 KB halves, which the session runs on: on 8 MB ones its ~2.5 MB
never fills one, so the gate requires at least 5 mature collections over the
session, counted by a2min on the bus (9 measured; HEAP.md "Long lists",
step 0). A light session, the same less those, runs under GC stress. Four planted REPL bugs
must be caught: a CR that does not end a line, an empty line compiled, no
prompt, a line read after the last one.

**On `.CONSOLE`** (plan 2, Task 8, 2026-12-05). GS/OS launching the VM from
a disk gives it no shell, and so no standard input or output: `GetStdRefNum`
answers ref 0. The VM then opens `.CONSOLE`, read and write, one ref both
ways (`memory.c con_open`, on first use: a run that says nothing makes no
GS/OS call, and bench is unchanged to the cycle). There it turns super
hi-res off (`$E0C029` bit 7, a write to `$E0C051`: GS/OS's boot leaves the
display in super hi-res, and the console driver writes the text page --
EMULATOR.md), prints `a2nix REPL: N bytes of C stack`, and does what a shell
did: the console driver gives each key as typed, high bit and all, and
echoes nothing, so the VM echoes each, takes Delete or Ctrl-H back a
character (BS SP BS on the screen), ends a line at a Return (a CR, which
starts a new line there; an answer ends in one too), and ends the input at
Ctrl-D on an empty line. Every other control key is dropped, and Tab is a
space (plan 2's final review): the arrows, Esc and Ctrl-L are the console
driver's commands -- echoed, they would move its cursor or clear its screen
-- and Down is a LF, which ended the line. On standard input and output
nothing changes.
`A2MIN_NO_STD=1` makes a2min's `GetStdRefNum` answer ref 0, as GS/OS's
does; a2min gives `.CONSOLE` the same input and output, accepts the two
display switches -- any other write to the I/O page is still to memory
nobody owns -- and says on standard error whether the display ended as text.
`repl-session.py --console --session console` is the gate: `1 + 2`, `1 + 23`
and a Delete, an 84-character line, `2 * 3 + 1` typed among Up, Right,
Esc, Ctrl-L, Down and a Tab, Ctrl-D, the transcript as a IIgs screen would
get it (`checks.repl` runs it, and five more plants: no echo, a Delete that
erases nothing, Ctrl-D not the end, control keys passed to the driver, the
display left as it was). Main segment +5: the console's refs and its flag.

**On the emulated IIgs** (plan 2, 2026-12-05): M3 on GS/OS itself. GS/OS
6.0.4 in MAME, with the card, launches the VM from a volume of its own, and
it answers at `.CONSOLE` as the host does: `just a2gs-repl` types a session
of seventeen lines -- the card's SHA-256, a file read through GS/OS, a
derivation, a 3,000-element `genList` promoted to the card, lookups in a set
on the card's heap, a line past 80 columns -- and compares each answer with `nix-instantiate`'s, in about 45
emulated seconds from power-on to the prompt ([RUNNING.md](RUNNING.md)
Route 3, "The REPL"; [EMULATOR.md](EMULATOR.md) "Our REPL answers"). The
binary is the one every a2min gate runs; nothing in it changed between
them.

**4c done** (2026-10-28): the session's 68 lines answer as the host's, 991M
cycles in all (the heavy lines are most of it), and the light session's 59
under GC stress. Bank 0 +6, the new `vm_entry`; each run some cycles more for
the call through the front end.

**What the session found** -- the VM's, not the REPL's, and recorded as
STATUS.md's next capacity item: a list is allocated in the nursery whole, so
one built at once that does not fit it is `E_NOMEM` -- `genList` reserves
its elements' thunks with the list, ~44 bytes an element, and stops at about
1,460 elements, where Nix goes on. And under GC stress, where every value is
promoted at once, the heavy line that builds 10,000 pairs is `E_NOMEM`
after two mature collections, alone as in a session.
