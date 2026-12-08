# unitron play

A headless Neo Geo Pocket (Color) for mapping a game by playing it: load a state, press buttons,
look at the screen, save a new state. It runs the **NgpCraft** emulator core by tixul (MIT,
https://github.com/Tixul/Ngpcraft_emulator, fetched at build time) with its high-level BIOS built in, so it needs no BIOS
file and no other program.

unitron play is the general part. Mapping a real game also takes scripts of your own (where its
RAM lives, how its menus are walked, what its data means); they drive `unitron play` and read the
files it writes. Those files are documented here so a script in any language can use them.
How to play a game this way cheaply and reproducibly: docs/play-agents.md.

## Commands

```
unitron play run ROM FROM NEW [SEQ ...] [--inputs FILE] [--dir DIR] [--lang en|ja] [--scale N] [--no-shots] [--no-trace]
unitron play script ROM ROUTE [--dir DIR] [--scale N] [--no-trace]
unitron play capture ROM ROUTE -o OUT --regions FILE --tick-pc PC --reset-pc PC --lever A --counter A [--rtc-addr A] [--seeds A] [--counter-width byte|word|long] [--rtc YYMMDDhhmmss] [--raw LIST] [--dump A-B] [--dump-every N] [--dump-ticks LIST] [--psg FILE] [--lines FILE [--lines-range A-B]] [--dir DIR]
unitron play calls ROM ROUTE --pc PC -o OUT [--max N] [--stack N] [--mem A-B] [--rtc YYMMDDhhmmss] [--dir DIR]
unitron play bmtrace info|ticks|diff|bytes FILE [FILE] [--first N] [--count N] [--tick N] [--range A-B | --region NAME --regions FILE] [--names FILE]
unitron play shot ROM STATE [--dir DIR] [-o PNG] [--scale N]
unitron play tiles ROM STATE [--dir DIR]
unitron play montage PNG [PNG ...] [-o PNG] [--cols N]
unitron play trace ROM [--dir DIR] [--addr A[-B]] [--regs A[-B]] [--regs-tsv FILE] [--unnamed NAMES] [--sym FILE]
unitron play hints ROM [--dir DIR] [-o HINTS] [--executed FILE]
```

- `run` loads state `FROM` (or `boot`: power on), plays each `SEQ` in turn and takes a screenshot
  after each (`DIR/shots/NEW_<i>_f<frame>.png`), then saves state `NEW` (`DIR/states/NEW.state`) and
  ORs the code it executed into `DIR/coverage.bin`, and merges what it saw into the trace,
  `DIR/trace.bin` (below; `--no-trace` skips it). It prints the screenshot paths, then
  `NEW: frame F, faults N, coverage C instruction addresses`. `--inputs FILE` first plays an input
  log (JSON `[[mask, frames], ...]`, the format of a state's `inputs`), for example to replay a
  state from `boot`, or a log recorded elsewhere.
- `capture` plays a route as `script` does (same frames, same states) and writes one record per
  *logic tick* of the game to OUT, for comparing a port or a rewrite with the original (below,
  "Capture"). It prints `OUT: N records, R resets, S state starts`.
- `calls` plays a route as `script` does and records each call of the routine at `--pc`: the
  machine at its entry and at its matching return, for golden tests of that routine in a port
  (below, "Calls"). It prints `OUT: N calls, R returned`.
- `bmtrace` reads the files of `capture` and compares two of them (below, "Reading captures").
- `shot` screenshots a saved state: it runs one frame with nothing pressed (the core draws the
  picture while a frame runs) and shows that; the state file is not changed.
- `run --until COND [--until COND ...] [--each SEQ] [--max N]`: after the sequences, play `SEQ`
  (default `w1`) again and again until one of the RAM conditions holds, at most N frames (default
  18000; exit code 3 if it gave up). One screenshot at the end. Conditions: below.
- `script` plays a route file (below): the deterministic way to play.
- `tiles` prints the screen as text: for both scroll planes, the 20 x 19 cells on screen as
  3-digit hex tile numbers (scroll applied). For a game with a tile font, a script of its own maps
  tile numbers to letters; for any game it shows layouts and maps without an image.
- `montage` puts screenshots side by side (4 per row by default), for reading several screens at once.
- `trace` reports on the trace: frames traced, code executed, ROM read as data, and every indirect
  jump or call site with the targets it took. With `--addr 4186` (or a range, `5740-5770`) it lists,
  for each work RAM address, every PC that read or wrote it and how often; `--sym FILE` (the
  `unitron asm --sym` format, `ADDR NAME` lines) shows each PC as the nearest routine + offset.
  `--regs 2016C0-2016FF` prints the register profile (below) of each instruction in that PC range
  that ran; `--regs-tsv FILE` writes it as TSV for tools (all PCs, or the `--regs` range): `pc`,
  `count`, then for XWA..XIZ the before AND, before OR, after AND and after OR, in hex.
  This is how a RAM address found by play (a counter, a flag) leads to the code that uses it.
  With `--unnamed NAMES` (a project's RAM names: `NAME equ ADDR` lines such as `ram/wram.inc`, or
  `ADDR NAME` lines) it lists what is left to name: every work RAM address the game used that has
  no name, in runs of consecutive addresses with their reads, writes and the routines using them;
  addresses up to 16 bytes after a name are listed apart as `NAME+n` (fields or elements,
  probably); a last line counts used / named / near a name / unnamed. Play more, name more, and
  the list shrinks: an empty list for a stretch of play means its RAM is mapped.
- `hints` turns the trace into a hints file for `unitron dis --hints` (docs/language.md, "Trace
  hints"): `code` for every target of an indirect jump or call (function pointers, `switch` jump
  tables), `pointers` for runs of 4-byte ROM values that were read and are executed code, `data`
  for ROM read as data and never executed. `--executed FILE` also lists every executed instruction
  address, for `dis --executed`.

Typical loop: play, `play hints ROM -o hints.txt --executed executed.txt`, then
`unitron dis ROM -o src/ --hints hints.txt --executed executed.txt`. Hints only add what play
showed, so the source still rebuilds the ROM byte for byte.
- `--dir` defaults to `play` in the current directory. `--lang` sets the console language (the
  byte a bilingual game reads at 0x6F87) when booting; a loaded state keeps its own.

Example:

```
unitron play run game.ngp boot title 'w300' 'A w60'
unitron play run game.ngp title menu 'A w30 D D A w60'
unitron play montage play/shots/menu_*.png -o m.png
```

## Input sequences

Tokens separated by spaces:

| Token | Does |
|---|---|
| `A` `B` `O` `U` `D` `L` `R` | press: hold 5 frames, release 8 (`O` is Option) |
| `UA`, `DR`, ... | press several buttons together |
| `wN` | wait N frames, nothing held |
| `aN` `bN` `oN` `uN` `dN` `lN` `rN` | hold that button N frames, no release |

A frame is 1/60 s. Menus usually want 20-40 frames between presses, and 60-120 after a screen change.

## Conditions

`ADDR[.w|.l]OP VALUE`: ADDR in hex, OP one of `==` `!=` `<` `>` `<=` `>=`, VALUE decimal or `0x`
hex; `.w`/`.l` read 2 or 4 bytes little-endian (default 1). Examples: `4186==0`, `574E.w<100`.
Quote them in a shell (`<` and `>`).

## Routes

A route is a text file of steps, played in order by `play script`. It is the record of how a
state was reached, so a whole run directory can be rebuilt from its routes, and the same route
always gives the same states. `#` starts a comment.

| Step | Does |
|---|---|
| `from boot [lang ja]` / `from STATE` | start: power on, or load a saved state |
| `seq TOKENS` | play input tokens |
| `each TOKENS` | what `until` plays between checks (default `w1`) |
| `max N` | frame limit for each `until` (default 18000) |
| `until COND [COND ...]` | play `each` until one condition holds; the script stops with an error if none does |
| `expect COND [COND ...]` | all must hold now, else the script stops with the line and the value found |
| `poke ADDR[.w|.l]=VALUE [...]` | write RAM now (ADDR hex, VALUE decimal or `0x` hex; `.w`/`.l` = 2/4 bytes little-endian, default 1); recorded at this frame (see below) |
| `save NAME` | save a state (its parent is the previous save, or the `from`) and merge the trace |
| `shot NAME` | screenshot, `DIR/shots/NAME_fFRAME.png` |

Example:

```
from boot
each A w40               # mash through text
max 20000
until 4190==0x10         # wait for a RAM value that marks the screen we want
expect 4186==0
save first_battle
shot first_battle
```

`poke` is part of the route like any input: `script`, `capture` and `calls` all apply it at the same
frame, so the same route still gives the same states and files. Each poke is also recorded in the
header of every state saved after it (`pokes`: `[[frame, addr, size, value], ...]`, frames since power-on;
omitted when there are none), because the input log alone no longer rebuilds the machine. To
replay a state's input log from `boot` or from an earlier state with `play run`, pass the header's
`pokes` as `--pokes FILE` next to `--inputs`: each is redone when play reaches its frame.

It prints one line per `save` and the path of each `shot`, nothing else. When a step fails, the
machine at that moment is saved as `ROUTENAME_fail` (the route file's name) for a look.

## States

`DIR/states/NAME.state`, little-endian:

| Part | Content |
|---|---|
| magic | `UNPLAY\0\1` |
| header | u32 length + JSON: `name`, `parent` (the state it was played from, `boot` for none), `rom_sha1`, `lang`, `frame`, `pokes` (only if the route poked: `[[frame, addr, size, value], ...]`), `inputs` (the whole input log since power-on: `[[mask, frames], ...]`; mask bits U 1, D 2, L 4, R 8, A 16, B 32, O 64), `faults` (`[[frame, status, pc], ...]`) |
| core | u32 length + bytes each: RTC, CPU, aux (sound CPU and chip, timers, pending interrupts), link cable (structs from `ngpc_core.h`) |
| memory | u32 length + 0x000000-0x00BFFF (I/O, work RAM, Z80 RAM, video) |
| flash | u32 count, then address + (u32 length + bytes) for each run of cartridge bytes the game changed (saves) |

So a script can read a state's RAM (work RAM 0x4000-0x6FFF is at offset 0x4000 of the memory
block) and its input log without unitron. A state is exact: loading it and playing on gives the
same machine, byte for byte, as playing straight through. The input log from power-on means any
state can also be replayed from `boot`.

A state only loads with the ROM it was saved from (`rom_sha1`) and the same core build.

## The trace

While tracing, every instruction the core runs is looked at as it retires (instruction fetches are
not counted as reads). A traced run is the same game as an untraced one, frame for frame; it is
about 1.3x as slow as an untraced one (the register profile adds ~5% of that). `DIR/trace.bin` holds the merged trace of every run in the directory:

| Part | Content |
|---|---|
| magic | `UNTRACE\3` (version 2 files still load, with an empty register profile) |
| header | u32 length + JSON: `rom_sha1`, `rom_size`, `frames` (frames traced, all runs) |
| reader | u32 length + one u32 per ROM byte: the first PC that read it as data, 0 = never |
| nread | u32 length + one u16 per ROM byte: data reads, saturating at 65535 |
| indirect | u32 length + records: u32 site, u32 count, then count x (u32 target, u32 times taken) |
| pointer reads | u32 length + (u32 address, u32 value) pairs: 4-byte ROM reads whose value (24 bits) was a ROM address |
| RAM reads | u32 length + (u32 address, u32 PC, u32 count) triples: work RAM (0x4000-0x6FFF) reads by PC |
| RAM writes | the same for writes |
| register profile | u32 length + records: u32 PC, u32 count (saturating), then for XWA, XBC, XDE, XHL, XIX, XIY, XIZ: u32 AND and u32 OR of the value before the instruction, then the same after it |

The register profile tells, per instruction, which bits of each register (current bank) were
ever 0 and ever 1: a bit with AND = OR was constant, AND 0 / OR 1 means it varied. So "the upper
word of XWA was always 0 here" is AND and OR both 0 in bits 16-31; runs merge by AND of ANDs, OR
of ORs and sum of counts. Every executed PC has a record, BIOS and RAM code included.

"Indirect" means a `jp` or `call` whose target is not in the instruction (`call XWA`,
`jp XIX+WA`, ...); returns are not included. Targets outside the ROM (BIOS calls) are kept in the
trace but not written as hints.

## Capture

`play capture` cuts the run into the game's own logic ticks. A tick ends each time the CPU arrives at
`--tick-pc`, the instruction a game's main loop runs before it waits for the next VBlank: a PC
breakpoint in the core, so the record is the machine just *before* that instruction. Arriving at
`--reset-pc` starts a new run: the next record is tick 0 with flag bit 0. So does a route's `from
STATE` (a loaded state): its next record is tick 0 with flag bit 2, a run that starts from the state
rather than from a reset (`from boot` reaches `--reset-pc` itself). A port replaying such a run loads
the machine from a dump of its first record (`--dump 0-...`) instead of powering on; the state's
flash (saves) is in the state file. The breakpoints and the
write logs are the only things armed, so a captured run is the same game as `script`, frame for
frame (the instruction trace is off while capturing). Run twice, a route gives the same file byte for byte.

The game-specific addresses are arguments: `--lever` (the input byte the game used this tick),
`--rtc-addr` (7 bytes) and `--seeds` (6 bytes), both optional (a game with no clock buffer or no
seeds leaves them out and the field is zeros), `--counter` (the frame counter the VBlank handler
increments; a record whose counter moved by more than 1 since the previous one gets flag bit 1, a
lag tick). `--counter-width` is the counter's size, `byte`, `word` or `long` (or 1, 2, 4; default
`long`): a game whose counter is a byte with other data after it needs `byte`, or the bytes after it
make every tick look like a lag tick. The counter counts modulo its width, so a byte that wraps from
0xFF to 0 moved by 1. `--rtc` sets the clock at boot, so a game that seeds from the clock does the same every
run. `--raw LIST` (repeatable; comma-separated hex addresses and ranges, `5D2A-5D2D,574C-574D`, at
most 4096 bytes in all) records those bytes as they are in every record and leaves them out of the
region hashes: each range's part inside a region is added to that region's mask, in the header too,
so a port hashing with the header's masks agrees. For bytes a port cannot reproduce exactly but can
check by a rule of its own (a pointer into the stack, a value read from an unset stack slot), where a
hash would leave only all or nothing. `--dump A-B` also writes memory 0x4000-0xBFFF of ticks A..B of the last run to `OUT.bmdump`;
`--dump-every N` adds every tick that is a multiple of N (0, N, 2N, ...) and `--dump-ticks LIST`
adds a comma-separated list of ticks and ranges (`0,60,120-125`), so a long route can be dumped
sparsely. The dumped ticks are the union of all three (ticks are decimal).
`--psg FILE` writes every write to the sound hardware as text, one per line: `frame tick cycle kind
address value` (address and value in hex, `cycle` the machine cycle). `kind` 0 is the sound CPU's
`OUT (n),A` (address = the port), 1 a sound CPU write to 0x4000-0x7FFF (the chip's registers), 2 a
main CPU write to a DAC register, 0xA2 (left) or 0xA3 (right), by a store or a micro-DMA: the
sampled voice, which does not go through the chip.
`--lines FILE` writes every write to the video registers with the raster line it landed on, for
checking HBlank effects (a scroll or window changed between lines) against a port: one per line,
`frame tick line cycle pc address value` (`line` the raster line, 0-151 visible and 152-198 in
VBlank, `cycle` the cycles into that line, then pc, address and value in hex). Writes by a micro-DMA
are there too, with the DMA's source address as `pc`. `--lines-range A-B` sets the addresses
watched (hex; default 8000-83FF, the K2GE registers and palettes). Like the other logs it leaves
the game as it is: the same route gives the same OUT with or without it.

**Region file**: one region per line, `name start end [mask A-B ...] [rep first length stride
count]`, hex, inclusive, `#` comments; all inside 0x4000-0xBFFF. A masked byte counts as 0 in the hash; `rep`
masks `count` runs of `length` bytes, `stride` apart (one field of each record of a table).

**OUT** (little-endian): magic `BMTRACE\2`, or `BMTRACE\3` with `--raw` (the last byte is the format
version), u32 length + JSON header (`version` 2 or 3, `rom_sha1`, `counter_width`, `tick_pc`,
`reset_pc`, `source`, `regions`: name, start, end, mask (with the `--raw` bytes inside the region);
`fields`: the addresses of `lever`, `rtc`, `seeds` and `counter`, `null` for one not given; older files
have no `fields`; version 3: `raw`, the `--raw` ranges `[[start, end], ...]` in the order given), then
records to the end of the file:

| Field | Size | Content |
|---|---|---|
| tick | u32 | ticks since the last reset (0 = the first record of a run) |
| frame | u32 | the core's frame number |
| lever | u8 | byte at `--lever` (0 in a run's first record) |
| flags | u8 | bit 0 first record of a run after a reset, bit 1 lag tick, bit 2 first record of a run from a loaded state (`from STATE`) |
| rtc | 7 | bytes at `--rtc-addr` (zeros without it) |
| seeds | 6 | bytes at `--seeds` (zeros without it) |
| counter | u32 | the counter at `--counter`, `--counter-width` bytes (zero-extended) |
| nsound | u8 | sound events in this tick (at most 255 written) |
| xsp | u32 | the main CPU's stack pointer XSP: tells which call chain the tick PC was reached from (a game with more than one wait loop) |
| hash | u32 x regions | CRC-32 (zlib) of each region, masked bytes as 0, in header order |
| raw | the `raw` ranges' size | version 3: the bytes of the `raw` ranges, in header order |
| sound | 2 x nsound | (port, value): `BC` + the byte in 0xBC when 0xBA was written (a command to the sound CPU); `B8` + a byte written to 0xB8 |

So a record is 32 bytes, then 4 per region, then the raw bytes (version 3), then 2 per sound event.
Version 3 differs from 2 only by the raw bytes; a capture without `--raw` writes version 2. Version 1 files (magic
`BMTRACE\1`, written before XSP was added) have no `xsp` field (28 bytes before the hashes), no
`version` and no `counter_width` in the header (the counter was always a long); a reader takes the
version from the magic.

`.bmdump`: magic `BMDUMP\0` + a version byte, u32 length + JSON (`version`, `first_tick`, `count`,
`ticks`: the tick of each block, in order, `run`, `base` 0x4000, `rom_sha1`, `xsp`: the XSP of each
dumped tick, in order; `run` counts the runs started, by resets and state starts, so 0 is a capture
with neither), then `count` x 0x8000 bytes, block `i` holding tick `ticks[i]`. The version
is 1 when the ticks are consecutive (block `i` is tick `first_tick + i`, which is all a version 1
reader knows) and 2 when they are not, so an old reader refuses a sparse dump instead of misplacing
its ticks. Older dumps have no `version`, `ticks` or `xsp`; a reader takes `first_tick + i` when
there is no `ticks`.

### Reading captures

`play bmtrace` reads every version of the capture files, so a port that writes the same format can
be compared with the original without a reader of its own:

- `info A.bmtrace`: records, runs (resets and state starts), lag ticks, sound events, the header, the first and last record,
  how many VBlanks each tick took (by the counter, modulo its width) and the XSPs at the tick PC.
- `ticks A.bmtrace [--first N] [--count N]`: one line per record (default the first 40).
- `diff A.bmtrace B.bmtrace`: for each raw field and each region, the first record where the two
  differ, in record order, then the ones that never differ. Each `--raw` range is a field (`raw
  A-B`) when both traces record the same ranges. `info` lists the ranges, `ticks` the bytes. The region lists must be the same.
- `bytes A.bmdump B.bmdump --tick N`: the bytes of tick N that differ, `0xADDR NAME+off: A xx B yy`,
  then a count. `--range A-B` or `--region NAME --regions FILE` limits it; `--names FILE` (`NAME equ
  ADDR` or `ADDR NAME` lines, as for `trace --unnamed`) names each address after the nearest name at
  most 0x40 below it.

## Calls

`play calls` stops on `--pc` (a PC breakpoint, so the CPU is about to run the routine's first
instruction) and keeps the registers, SR, the `--stack` bytes above the return address (stack
arguments; default 16) and memory `--mem` (default 4000-BFFF) there. The return address is the
4 bytes at XSP; the matching return is the first time the CPU arrives at that address with XSP
above the entry's (a `RETD n` included), and there it keeps the registers, SR and the same memory.
A recursive routine's calls are matched innermost first. A call whose stack was unwound past it
before it returned (an outer call returned first), or still open when the route ends or a new
`from` starts, has no return. `--max N` (default 100) records the first N calls; the route plays to
its end, the same game as `script`. A routine entered by a jump rather than a call takes the
caller's return address, so its "return" is the caller's.

**OUT** (little-endian): magic `BMCALLS\1`, u32 length + JSON header (`version` 1, `rom_sha1`,
`source`, `entry_pc`, `count`, `stack_bytes`, `mem_start`, `mem_end`), then `count` records:

| Field | Size | Content |
|---|---|---|
| index | u32 | the call's number, from 0, in the order of entry |
| flags | u32 | bit 0 returned, bit 1 no return (unwound, or open at the end) |
| frame in, frame out | u32 x 2 | the core's frame number at entry and at return (0 without a return) |
| return PC | u32 | the return address at entry |
| entry registers | u32 x 9 | XWA, XBC, XDE, XHL, XIX, XIY, XIZ, XSP, then SR |
| return registers | u32 x 9 | the same at the return (zeros without one) |
| stack | `stack_bytes` | the bytes at XSP+4.. at entry |
| memory in | mem_end - mem_start + 1 | memory at entry |
| memory out | the same | memory at the return (zeros without one) |

So a record is 92 bytes, then the stack bytes, then twice the memory size.

## coverage.bin

One bit per ROM byte, set where an instruction started executing (byte `i`, bit `b` = ROM
address `0x200000 + 8*i + b`), merged over every `run` in the directory.
