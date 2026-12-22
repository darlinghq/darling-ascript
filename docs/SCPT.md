# Compiled script files (.scpt)

This is our own description of the files `osacompile` writes, inferred by black-box
observation only:

- we compiled scripts that we wrote ourselves (the corpus in `corpus/cases` and
  small probes) with `osacompile` on macOS 26.7.3 and Mac OS X 10.14.4;
- we compared the output files while changing one thing at a time;
- we read the files back with `osadecompile` and ran them with `osascript`.

No Apple binary (AppleScript.component, OpenScripting, osascript, …) was inspected,
and no compiled script shipped with the OS was used as material. Everything below is
inference from those experiments, and names are ours.

Both macOS versions wrote byte-identical files for every corpus script.

The test files are `corpus/scpt/*.scpt`, with the text `osadecompile` printed for
each in `*.dec`. `tools/corpus.py decompile` compares our decompiler with them, and
`SCPT=1 tools/corpus.py run` runs the compiled files against the recorded osascript
results.

## Overall layout

```
"FasdUAS 1.101.10"        16 bytes: magic "FasdUAS " and a version string
record...                 the object stream
[00]                      one padding byte when needed for an even length
"ascr" u32 0xfadedead     12-byte trailer
```

The 32-bit word in the trailer was `0x0001000c` in files without the padding byte
and `0x0001000d` in files with it.

All numbers are big-endian. Compiling the same text twice gives identical files.
After `osascript` runs a file, it writes the file again with the new values of
properties and globals (see "Script state"). The test files were never run.

## Records

Each record starts with a tag byte and a signed 16-bit object id. Other records
refer to an object by its id. Ids from 0 up are shared structure; negative ids
(-1, -2, …) are leaf values. The layout after the id depends on the tag:

| tag | layout after the id | meaning |
|-----|---------------------|---------|
| 01 | u16 value | small constant; value 0 is "nothing" (an absent part) |
| 02 | u16 n, n ids | pair list: (item, rest); an empty 02 ends the list |
| 03 | u16 value | integer from -32768 to 32767 (two's complement) |
| 06 | u16 n, n ids | labeled list: (label, value, rest); empty ends it |
| 07 | u16 len, bytes | 32-bit integer (len 4) |
| 08 | u16 len, bytes | IEEE double (len 8) |
| 0a | u16 len, u8 kind, len bytes | Apple Event codes, see below |
| 0b | u16 len, u8 kind, len bytes | identifier (kind 30) or enumerated value (kind 0b) |
| 0c | u16 len, bytes | comment text in Mac Roman: u16 length, text, 4 more bytes |
| 0d | u16 n, u8 kind, u16 flags, u16 from, u16 to, n ids | source tree node |
| 0e | u16 n, u8 kind, n ids | vector; kind b1 is a text, 0f/10 are structures |
| 0f | u16 len, u8 kind, len bytes | typed data; kind 0d: 4-byte type and its bytes |
| 10 | u16 n, n ids | vector |
| 11 | u16 len, bytes | raw bytes: UTF-16 text, or compiled code |

Data kinds seen in tags 0a, 0b and 0f:

- 0a: a 4-byte class, property or keyword code (`pcls`, `cobj`, `ret `);
- 0b: an enumerated value, a type code followed by a value code (`boovtrue`,
  `conscase`, `olierndU`, `kfrmID  `);
- 2e: an event: class and id codes (8 bytes), a target code, two flag words and a
  result type (24 bytes in total);
- 30: an identifier: u16 length and the name in lower case, then u16 length and the
  name as written, which is empty when it is the same. The names are UTF-8;
- 0d: a descriptor: `ldt ` with a signed 64-bit count of seconds since
  1 January 1904 (local time), or `furl` with a file URL.

A text (`0e`, kind `b1`) refers to a `11` record that holds UTF-16BE.

The record `0e` with kind `15` holds a property of a value that was resolved when
the script was compiled, such as `class of 1`: (value, property code).

## The root object

Object 0 is a vector (`0e`, kind 0f) of four parts:

1. absent;
2. the source tree of the whole script (see below);
3. an empty vector;
4. the script state.

## Source tree

The script text is kept as a tree of `0d` nodes. `osadecompile` writes this tree back
as text, so it holds the original's identifiers, comments, synonyms and explicit
parentheses. `from` and `to` are token positions in the original text. The
decompiler does not need them.

The flags word selects the surface form. In most nodes, bit 8 (`0x100`) picks a
synonym and the low byte a variant.

| kind | parts | written as |
|------|-------|------------|
| 6b | pair list | a block of statements |
| 6c | expr, comment (0c), comment (text) | a line. Flags: 2 plain, 1 `--` comment, 6 `#` comment, 5 parenthesised expression, 0x100 "the" before it, 9 with a line continuation |
| 6d | value | a literal: 03, 07, 08, text, 0a code, 0b enumeration, 0f descriptor |
| 6f | identifier or code | a variable, or a predefined one such as `return` |
| 31 | code | a class or constant name used as a value (`pi`, `linefeed`) |
| 4a | pair list | `{a, b}` |
| 4b | labeled list | `{a:1, b:2}`; a label is an identifier or a property code |
| 6e | element, container | `x of y`; flags 1 `my x`, 2 `its x`, 3 `y's x`, 0x100 `x in y` |
| 32 | class | `every item`; flags 1 plural (`items`) |
| 33, 3c | class | `some item`, `middle item` |
| 34 | class, index | `item 1`; flags 1 ordinal (`first`, `last` for -1), 0x100 `front`, 0x101 `back` |
| 35 | class, key, key form | `character id 65` (form `kfrmID  `) |
| 36 | specifier, test | `x whose test`; flags 1 `where` |
| 37 | class, from, to | flags 0x100 `items 1 thru 2` (`text 1 thru 2`), 0x101 `through`, 0 `text from x to y` with specifiers as bounds |
| 38, 39 | class | `item before`, `item after`. The container follows without "of" |
| 3a, 3b | — | `beginning`, `end` |
| 3d | a, b | `=`; flags 1 `is equal to`, 2 `equals`, 3 `is` |
| 3e | a, b | `≠`; flags 1 `is not equal to`, 0x100 `is not` |
| 3f, 40, 41, 42 | a, b | `>` `≥` `<` `≤`; flags 1 the "is greater than" phrase, 0x100 the negated phrase of the opposite operator (`is not less than or equal to`), 0x101 `comes after` / `does not come before` / `comes before` / `does not come after` |
| 43, 44 | a, b | `starts with` (0x100 `begins with`), `ends with` |
| 45 | container, item | `contains`; flags 1 `item is in container` |
| 48 | x | `not x`. Over 45/43/44 it is written `does not contain`, `is not in`, `does not start with`, `does not end with` |
| 46, 47 | a, b | `and`, `or` |
| 5b–63 | a, b | `+` `-` `*` `/` `div` `mod` `^` `&` `as` |
| 64 | x | unary minus |
| 65 | x | `get x` |
| 66, 67 | — | `me`, `it` |
| 4e | x | `a reference to x` |
| 49 | name, direct or arguments, labeled list | a command or call; see below |
| 4c | x or absent | `return` |
| 4d | call | `continue call` |
| 52 | event, message, labeled list | `error`, and the pattern of `on error` |
| 53 | — | `exit repeat` |
| 72 | value, target | `set target to value` |
| 73 | value, target | `copy value to target` |
| 5a | condition, then, else-ifs, else | `if`; flags 1 one line. Else-ifs: pair list of condition, block, condition, block, … |
| 54 | body | `repeat` |
| 55 | body, count | `repeat n times` |
| 56, 57 | body, condition | `repeat while`, `repeat until` |
| 58 | body, variable, list | `repeat with x in list` |
| 59 | body, variable, from, to, by | `repeat with x from a to b by c` |
| 4f | body, target | `tell`; flags 1 `tell x to statement` |
| 50 | body, considered, ignored | `considering … but ignoring …` / `ignoring …` |
| 51 | body, error pattern (52), handler | `try … on error … end try` |
| 74 | body, seconds | `with timeout of n seconds` |
| 75 | body, session | `with transaction` |
| 77 | body, target | `using terms from` |
| 69 | signature (49), body | handler definition; flags 0x100 `to` instead of `on` |
| 68 | name, body | `script name` |
| 6a | name, value | `property name : value` |
| 70, 71 | pair list of identifiers | `global`, `local` |

Inside blocks, statements stand alone. They are wrapped in a `6c` line only when
they carry a comment. At the top level every statement is in a `6c` line. The empty
line node at the end stands for the final line break.

### Commands and calls (49)

- **Handler call.** The name is an identifier, and the second part is the pair list
  of positional arguments (`f(1, 2)`).
- **Labeled call.** Flags 1. The second part is the direct parameter, written after
  `of`, and the third part lists the labeled parameters:
  - preposition codes (`at  `, `by  `, `thru`, `from`, `on  `, `to  `) are written
    as the word;
  - user labels with `true`/`false` are written `with x` / `without x`;
  - other user labels are written `given x:value`.
- **Command.** The name is an event record (0a, kind 2e). Flags 2: a direct
  parameter follows the command; flags 1: it follows after `of` (`count of x`).
  Labeled parameters use the event's keyword codes. Boolean parameters are written
  `with` / `without`.

Events seen so far:

| event | command | parameter codes |
|-------|---------|-----------------|
| `ascrerr ` | `error` | `errn` number, `erob` from, `ptlr` partial result, `errt` to |
| `misccurd` | `current date` | |
| `corecnte` | `count` | `kocl` each |
| `sysoexec` | `do shell script` | `alen` altering line endings |
| `sysorond` | `round` | `dire` rounding: `olie` + `rndU`/`rndD`/`rndN`/`rndZ`/`rndS` |
| `sysooffs` | `offset` | `psof` of, `psin` in |
| `sysorand` | `random number` | `from`, `to  `, `seed` |
| `ascrcmnt` | `log` | |
| `aevtoapp` | `run` | |
| `sysocton`, `sysontoc` | `ASCII number`, `ASCII character` | |
| `sysoGMT ` | `time to GMT` | |

### Parentheses

Explicit parentheses are `6c` nodes with flags 5. The decompiler also adds
parentheses of its own: an operand is set off when it binds more loosely than its
operator. For this rule:

- a reference (`x of y`, `my x`) counts as between `+` and `&`;
- a handler call counts as between `*` and `+`;
- `contains` / `is in` bind more tightly than `as`;
- a power on the right of an operator is always set off.

Some examples:

- `(length of {1, 2}) + 1`;
- `n * (fact(n - 1))`, but `1 + f(n - 1)`;
- `year of (current date) > 2000` gets no extra parentheses.

### Compile-time folding

The compiler resolves some expressions before storing them. As a result,
`missing value + 1` is stored and written back as `missing value 1`, and `-"3"` as
`"3"`. Running the compiled file matches what osascript does with the source text.

## Script state and code

The fourth root part (a `10` vector) is the script state: the parent, a vector of
names (the run handler's event and the script's properties and globals), then a
value for each name.

- **Run handler.** Its value is a `0e` vector of kind 10. Its parts are, in order:
  the event; a `6b` node with the handler's statements, shared with the source tree;
  an absent part; an empty list; a vector that was empty in all files; a vector of
  literals; and a
  `11` record with the handler's compiled code.
- **Values.** Values of properties and globals are stored as records (`03`, `07`,
  text, …). `osascript` rewrites them after a run (see "Saved values" below).

The compiled code is a byte code. Examples:

- `6b 0f`: the script `1`;
- `6b 6c 1e 0f`: the script `1 + 2`;
- `e0 45 d1 4f c1 0f`: `set x to 5` followed by `x`.

Its opcodes are not documented here yet. Our reader does not use the code, because
the source tree has everything needed to compile the script again.

### Saved values

The samples are `corpus/scpt-state`. Each script was compiled with `osacompile`
(macOS 26.7.3) and then run once by `osascript`; the `.scpt` there is the
rewritten file. A second run printed `.expected`. Every value kind below
survived that second run.

- **Names.** After a run the names vector has, in order:
  - the properties;
  - handlers;
  - the run handler's event;
  - every global variable;
  - every top-level variable the run assigned (`set v to 3` without a
    declaration);
  - sometimes absent (`01`) names with absent values.

  Names are identifiers (`0b` kind 30). Their order is the order of first
  definition.
- **Shared values.** A value reached under two names is one record, referenced
  twice. Examples: a property set to a date another variable also holds; a
  property set to a handler or to a script object the script declares.
- **Value records** (value kinds as in "Records"):

  | Value | Record |
  |---|---|
  | integer | `03` (signed 16 bit) or `07` (32 bit) |
  | real | `08` |
  | text | `0e` kind b1 pointing to an `11` record of UTF-16BE text |
  | boolean | `0a` kind 0b: `boov` + `true`/`fals` |
  | constant | `0a` kind 0b: type code + value code (`savo` `yes `) |
  | class | `0a` kind 0a: the code; `missing value` is the class code `msng` |
  | list | `0e` kind 04: item count (`03`), then a `0e` kind 00 vector of the items (absent when empty) |
  | record | `06` triples (label, value, rest) ending in an empty `06`. A label is an identifier for a user label, or an `0a` kind 0a code for a keyword (`pnam`, `pcls`). |
  | date | `0f` kind 0d: `ldt ` + 8-byte seconds since 1904 |
  | file | `0f` kind 0d: `furl` + the file URL |
  | raw data | `0f` kind 0d: type code + bytes |
  | handler | the handler's `0e` kind 10 record |
  | script object | `0e` kind 0f: name, the script's source tree, an absent part, and its own state vector (enclosing script's state, names, values) |
  | reference | `0e` kind 14 around an object-specifier-like `0e` kind 18. Not decoded. |

`readScriptState` (src/core/scpt.cpp) turns this into the same saved-state
structure that our stored form uses ([STORE.md](STORE.md)). Both `asrun` and
`OSALoad` apply it after compiling the decompiled source:

- properties take their saved values;
- script objects the script declares get their own properties back;
- the remaining names become global variables of the script, which is how a
  global keeps its value between runs.

Saved references are skipped, so those variables keep their initial value. The
test is `tools/scpt-state-test.py` (ctest `scpt-state`). It knows two
differences: the `file` case, whose path depends on the host's volumes, and the
`ref` case. `asrun` does not write values back into the file the way `osascript`
does, because writing `.scpt` is not possible yet (below).

## What the reader does

`decompileScript` (src/core/scpt.cpp) parses the records and writes the source tree
back as text, which the interpreter then compiles. `asrun FILE.scpt` runs a compiled
file, and `asrun --decompile FILE.scpt` prints its text like `osadecompile`.

Not done yet:

- line continuations (`¬`) are not written back;
- saved references are not loaded (see "Saved values");
- writing `.scpt` files. A file that `osascript` accepts needs the compiled code as
  well as the source tree, and the code's opcodes are not known yet.
