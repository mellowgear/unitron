# unitron data

A game's data tables (stats, names, pointer tables, text) as C++ source to edit, for a program
that rebuilds the game's data at compile time (a native port). A data manifest (JSON), made once
from a disassembly by the project's own generator, holds the structure of every table and no ROM
bytes; `unitron data extract` reads the bytes from the user's ROM and prints them in that
structure. `unitron asm --line-map` gives such a generator the address and size of every source
line (README, "Line map").

```
unitron data extract --rom ROM --manifest M --out DIR [--namespace NS] [--unit-macro NAME] [--no-unit-file] [--force] [--only PATH...]
```

It writes only the files under DIR that are missing, so edits are never overwritten. `--force`
rewrites every file; `--only PATH...` rewrites the files or folders given (relative to DIR; a path
starting with DIR also works). The three headers (`labels.hpp`, `charmap.hpp`, `macros.hpp`) come
from the manifest alone, so they are rewritten whenever they no longer match it. The ROM must
have the manifest's SHA-1.

`--namespace` (default `data`) is the namespace of the generated code; `--unit-macro` (default
`DATA_UNIT`) the macro that registers one table; `--no-unit-file` leaves out its `"file"`
argument (the program records the source file itself, e.g. with `__FILE__`).

## What the program provides

The generated files are calls of the program's own data writer, which unitron does not supply:

- `data/encode.hpp`: `Writer` (with `label`, `db`, `dw`, `dd`, `dl`, `dfb`, `dfw`, `slot`,
  `rows`, `b`, `w`, `l`, `bcd`, and one method per text command of the charmap; with named
  charmaps also `text(const charmap::Charset&, const char*)`), `ref(label)` and
  `ref(label, offset)`; with `at:` values, `at("Label")` and its forms `at("A") - at("B")`,
  `at("A") + N`, `at("A") - at("B") + N`, which `db`/`dw`/`dd`/`dl` take (see "Label
  expressions"); the functions that `call` macros name; the unit macro `NAME(var, "file", address, size, [](Writer& w) {...})` (without `"file"` under `--no-unit-file`),
  the types `u8`..`u32`, `s8`..`s32`, and a namespace `k` (reachable from the generated
  namespace) holding the constants that `k:` values name;
- `core/types.hpp` (for `labels.hpp` and `charmap.hpp`) and `data/writer.hpp` (for `macros.hpp`).

## The manifest

```json
{
 "format": "mygame-data-manifest",
 "rom": {"sha1": "…", "base": 2097152, "name": "My Game"},
 "charmap": {"chars": [{"key": "a", "code": 1}], "commands": [{"name": "text", "code": null}, {"name": "done", "code": 255}]},
 "macros": [{"name": "pair", "params": ["lo", "hi"], "body": [{"param": "lo", "width": 1}, {"param": "hi", "width": 1}]}],
 "symbols": [{"name": "Names", "address": 2097168, "defined": true}],
 "files": [{"path": "text/names.cpp", "source": "src/text/names.asm", "header": [" a comment line"]}],
 "units": [{"name": "Names", "var": "kNames", "address": 2097168, "size": 10, "file": "text/names.cpp",
            "start_labels": ["Names"], "items": [{"t": "text", "kind": "text", "len": 3}, {"t": "text", "kind": "done"}]}]
}
```

`format` must end in `-data-manifest`. Numbers are JSON numbers.

- `charmap`: the characters (`key`, UTF-8, and `code`) text is printed in (a byte with no key is
  printed `{XX}`), and the text commands: `code` null for plain text, else the command's byte.
- `charmaps` (optional): more character maps by name, each `{"source", "chars"}` (no commands):
  a charset's tile strings, ASCII strings. A text item or a text field names one with `charmap`
  / `text`; `charmap.hpp` then also has `struct Charset` (entries, count, ascii), `kDefault` (the
  charmap above) and one `Charset` per name, and the text is printed `w.text(charmap::NAME, "…")`.
- `macros`: record macros, each a list of parameters and a body in ROM order: `{"param", "width"}`
  or `{"value", "width"}` (a fixed value, checked against the ROM: an opcode). A macro is printed
  `NAME(w, args)` and written into `macros.hpp`; one with `"call": "FN"` is printed `FN(w, args)`
  and is not written there: FN is the program's own (a bytecode's instructions, say
  `"call": "vm::jump"`), with the parameters in the macro's `params` order.
- `symbols`: every label a table names (`ref:`, `at:`, `label:`), with `defined` true for those a
  unit defines; `format_symbols`: more labels, for `lo:` values only. `labels.hpp` lists the
  defined ones by name (`kDefaults`) and, when there are any, the others too (`kFixed`, sorted by
  name in byte order): labels no unit defines (code), which stay where they are.
- `files`: one C++ file each: `path` (under DIR), `source` (named in its comment; a leading
  `src/data/` or `src/` is dropped for the unit's file name), `header` (comment lines). A file
  with `record` is a table of records: `struct`, `array`, `size`, `fields` (`name`, `width`,
  optional `count`, `signed`, `bcd`, or `text`: a charmap name, "" the default, for a string in
  `width` bytes padded with `pad`, a `const char*` field) and `rows` (each `v`: one list of value formats per field, or
  `fill`: true; `c`: a comment). A file with `shared` (`function`, `items`) prints the items once as
  a function its units call.
- `units`: the tables: `name`, `var`, `address`, `size`, `file`, `start_labels` and `items`:
  `{"t": "label", "name"}`, `{"t": "comment", "c"}`, `{"t": "slot", "width", "pad"}` (strings
  padded to a fixed width), `{"t": "text", "kind", "len"}` (a text command; `len` characters of
  string; `charmap`: a named charmap), `{"t": "records", "struct", "array", "size", "fields",
  "rows"}` (a record table inside a unit, as a file's `record`: its struct and rows are printed
  before the file's units and the unit writes `w.rows(array)`; struct names are unique in a file),
  `{"t": "stmt", "op", "v"}` with op `db`, `dw`, `dd`, `dl` (one value format per value),
  `dfb`/`dfw` (with `count`) or a macro's name. Any item may have a comment `c`. Every unit must
  cover exactly its `size` bytes.

### Value formats

How a value is printed: `d` decimal, `sd` signed, `sdc` signed with the value as a comment, `bcd`
a BCD number as decimal, `dN` decimal with N digits, `xN` hex with N digits, `hcN` hex with an
`NNNNh` comment, `c:TEXT` hex with a comment, `nc:TEXT` signed with a comment, `k:NAME` the
constant `k::NAME` (or an expression of constants and numbers: `k:BS_PROGRAM+3` prints
`k::BS_PROGRAM + 3`, every name with `k::`; the value is not checked against the ROM, so the
generator checks it), `ref:Label` or `ref:Label+N` a label's address (`ref(lbl::Label, N)`),
`lo:SYM:OFF:TEXT` the address of SYM + OFF with a comment, `cpp:TEXT` the C++ text as it is (a
name of the program's, `vm::ResetScreen`; not checked, so the generator checks it), `at:EXPR` a
label expression (below), `label:NAME` or `label:NAME-BASE` a label operand of a `call` macro,
printed as the string `"NAME"` (the function computes the value; the ROM's value is checked to be
NAME's address, or NAME - BASE).

### Label expressions

`at:EXPR` writes a value that depends on where labels are: `LABEL`, `LABEL-LABEL`, either with
`+N` or `-N` (N decimal or 0x hex), as `at("A")`, `at("A") - at("B")`, `at("A") - at("B") + N`.
The value is checked against the ROM from the manifest's `symbols`. The writer records it as a
fixup and computes it once the labels are placed, so inserting bytes before a label moves the
values that name it: a jump table's offsets, a header's `data - code`, a bytecode's jump targets
(with `call` macros taking `label:` operands). How and when the writer resolves them is the
program's: for example a difference of two labels of one unit, or of two `kFixed` labels, at
compile time, and the rest when the units are laid out; a value that does not fit its width is an
error either way.

```json
{"t": "stmt", "op": "dw", "v": ["d", "at:Prog.data-Prog.code"]}
{"t": "stmt", "op": "op_jump", "v": ["label:Prog.l_0007-Prog.code"]}
```

prints

```cpp
w.dw(0, at("Prog.data") - at("Prog.code"));
vm::jump(w, "Prog.l_0007");
```

(tests/data/fixups: the manifest, the ROM and the files it writes).
