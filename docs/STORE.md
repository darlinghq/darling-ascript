# Stored scripts (`OSAStore`)

`OSAStore` writes, and `OSALoad` reads, a stored form of our own. It holds the
script's source and the values of its persistent variables. `OSALoad` compiles the
source again and puts the values back. We use our own form rather than the
`.scpt` format that `osacompile` writes because writing `.scpt` needs bytecode we
do not know yet (see [SCPT.md](SCPT.md)). `OSALoad` reads both. The descriptor
type is `typeOSAGenericStorage` (`'scpt'`).

Code: `src/osa/store.*`. Tests: `testStore` in `tests/osa_test.cpp`.

## Layout

All integers are big-endian. A *string* is a `u32` byte count followed by that
many bytes of UTF-8.

| Field | Contents |
|---|---|
| magic | the four bytes `dasc` |
| version | `u16`, currently 1 |
| flags | `u16`. Bit 1 means the script is a compiled script that is no script context (see DARLING.md); without it a loaded script is a context. Bit 0 means the script was stored with `kOSAModePreventGetSource`; `OSAGetSource` then refuses the loaded script with `errOSASourceNotAvailable`. The source is still present, because it is the only code form we have, so this flag does not hide the source from anyone who reads the bytes. |
| sources | `u32` count, then that many strings. The first is the script. The others were compiled into it with `kOSAModeAugmentContext`, in order. |
| state | see below |
| trailer | `ascr` `00 01` `00 0c` `fa de de ad`. This is the 12-byte trailer that ends the generic storage data `osacompile` writes (component subtype, version, trailer length, marker; see SCPT.md). It identifies the AppleScript component as the owner of the data. When the data before it has an odd length, a zero byte is added first and the length field is `00 0d`, as `OSAAddStorageType` does on macOS (the storage type calls recognise a trailer only in data of even length). |

**State**: a `u32` entry count, then the entries. Each entry is:

- a `u8` kind:
  - 0 = value;
  - 1 = a script object the script declares (`script name ... end script`);
  - 2 = the script's handler named by *ref*;
  - 3 = the same script object as the entry named by *ref*;
- a `u8` that is 1 for a global variable of the top-level script and 0 for a property;
- the name (string);
- by kind: a value (0); a nested state of the script object's own properties (1); the *ref* string (2 and 3).

**Values**: a tag byte followed by the payload.

| Tag | Value | Payload |
|---|---|---|
| `i` | integer | `i64` |
| `r` | real | IEEE double, as `u64` |
| `t` | text | string |
| `b` | boolean | `u8` |
| `d` | date | double: seconds since 1904-01-01 00:00 local time |
| `c` | class | `u32` code |
| `k` | constant | `u32` code |
| `m` | missing value | none |
| `n` | null | none |
| `f` / `a` | file / alias | string: POSIX path |
| `x` | raw data | string: the type code followed by hex digits, as in `«data TTTThh..»` |
| `l` | list | `u32` count, then the items |
| `R` | record | `u32` count, then for each field: `u32` code (0 for a user label), label string, value |

Some values have no stored form, and those entries are left out. On load the
variable then keeps the initial value its declaration gives it. These are:

- references;
- script objects other than those the script declares, or other than a property
  holding one of them;
- handlers of other scripts;
- lists and records that contain any of the above.

Two variables that shared one list are stored as two separate lists.

## Loading

The first source is compiled, then the others are compiled into it as with
`kOSAModeAugmentContext`. Then the entries are applied:

- a property takes its stored value;
- a script object the script declares gets its own properties back (recursively);
- names that are not properties become global variables of the script.

Entries naming nothing the script has are ignored. A script edited between storing
and loading therefore keeps the values of the properties that still exist.

## Choices where the OSA documentation leaves room

- **Globals.** A script run without a context keeps its global variables in itself.
  That is why they are stored with it: osascript keeps them in `.scpt` files too.
  A script run in a context (`OSAExecute` with a context ID) keeps them in the
  context.
- **Context parent.** While a script runs in a context, the context is its parent,
  unless the script declares a parent of its own. That lets the script use the
  context's properties and handlers.
- **Augmenting.** `kOSAModeAugmentContext` adds new properties with their
  initial values and adds or replaces handlers. The newest top-level statements
  become the context's run code. Properties the context already has keep their
  current values.
- **New names.** `OSASetProperty` without `kOSAModeDontDefine` makes a new
  property.
- **Missing names.** A name that does not exist is a script error -2753 ("The
  variable x is not defined."), which `OSAScriptError` then reports.
