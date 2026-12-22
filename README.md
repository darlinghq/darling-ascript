# AppleScript language core

A clean-room AppleScript interpreter, written from scratch for
[Darling](https://www.darlinghq.org/). Phase 1 is the portable language core
plus a test driver, `asrun`. The driver takes `osascript`-style options, so the
same script can run on a Mac and here and the outputs can be diffed. The later
phases, which integrate the core into Darling as the AppleScript OSA component,
are planned in [docs/PHASES.md](docs/PHASES.md).

Copyright (C) 2026 Lubos Dolezel. Licensed GPL-3.0-or-later (see
[COPYING](COPYING)).

## Sources

The core is built only from these sources:

- Apple's public documentation:
  - the [AppleScript Language Guide](https://developer.apple.com/library/archive/documentation/AppleScript/Conceptual/AppleScriptLangGuide/);
  - the Open Scripting Architecture and Apple Events references;
  - the Standard Additions dictionary descriptions.
- The public SDK headers (`AEDataModel.h`, `AERegistry.h`, `ASRegistry.h`,
  `OSA.h`), for four-character codes.
- Black-box observation of `osascript` on real Macs (macOS 26.7.3 and
  Mac OS X 10.14.4), recorded in the corpus.
- The public Unicode mapping table for Mac OS Roman, used by
  `ASCII character`.
- For compiled script files: files that `osacompile` wrote for our own scripts,
  compared with each other, read back with `osadecompile` and run with
  `osascript` ([docs/SCPT.md](docs/SCPT.md)).

No Apple binaries were disassembled. No other AppleScript implementation was
consulted. Comments paraphrase the documentation and link to it rather than
quote it. Every behaviour that rests only on observation is marked `QUIRK:` at
the place in the code where it is implemented.

## Architecture

```
src/core/            portable language core (C++17, standard library only)
  lexer.*            tokens; comments become line-break tokens (see below)
  parser.*, ast.h    recursive-descent parser -> syntax tree; constant folding
  value.*            value model, one value kind per AEDesc type; result formatting
  text.*             UTF-8, grapheme clusters, words, paragraphs, comparison with
                     considering/ignoring attributes
  runtime.h          Interpreter, ScriptObject, Frame, ScriptError
  interp.cpp         statements, name resolution, handlers, script objects, tell
  ops.cpp            coercions, operators, element/property access
  dates.cpp          calendar arithmetic, date formatting/parsing per locale
  builtins.cpp       count/run/log + Standard Additions computation commands
  scpt.*             reader for compiled script files (.scpt) and decompiler
  host.h             interface to the OS (time, shell, log, paths, random seed)
src/host/posix_host.* Host implementation for Linux/POSIX
src/asrun/main.cpp   osascript-like driver
src/osa/             the OSA scripting component (phase 2a): Value <-> AEDesc
                     conversion, the OSA calls and the stored form (docs/STORE.md),
                     on the Apple Event Manager API
tests/osa_test.cpp   unit tests of the component, run against tests/ae_memory.cpp,
                     an in-memory stand-in for the Apple Event Manager
corpus/cases/*.txt   black-box test scripts, one topic per file
corpus/expected/<os>/ recorded osascript results per macOS version (+ LOCALE)
corpus/scpt/         the corpus compiled by osacompile (.scpt) and osadecompile text (.dec)
tools/               corpus runner and Mac batch scripts
```

**Value model.** Each `Value` kind maps to one Apple Event descriptor type:

| Value | Descriptor type |
|---|---|
| integer | `typeSInt32` |
| real | `typeIEEE64BitFloatingPoint` |
| text | `typeUnicodeText` |
| boolean | `typeBoolean` |
| list | `typeAEList` |
| record | `typeAERecord` (user labels in `usrf`) |
| date | `typeLongDateTime` |
| class | `typeType` |
| constant | `typeEnumerated` |
| reference | `typeObjectSpecifier` |
| script | `typeScript` |
| file | `typeFileURL` |
| alias | `typeAlias` |

The phase 2 conversion to and from `AEDesc`, on Darling's `AEDescriptors.c`, is
therefore a direct mapping. Lists, records, dates and script objects are shared
by `set` and duplicated by `copy`, as the language guide specifies.

**OS separation.** The core never calls the OS. Wall-clock time, the time-zone
offset, `do shell script`, `log` output, volume names, path canonicalisation
and the random seed all go through `as::Host`. Phase 2 adds Apple-event sending
and scripting-addition dispatch to the same interface. Regional settings
(decimal separator, date format) are a `LocaleSettings` value that the host
supplies.

**Errors.** `ScriptError` carries the number, the message value and the
optional `from`, `partial result` and `to` parts, plus a source range. When no
explicit range is set, the range is the last evaluated leaf of the expression.
That matches the character offsets osascript prints in most cases.

## Build

```
cmake -S . -B build
make -C build -j2
build/asrun -e '1 + 1'
build/asrun -s s script.applescript
```

`asrun` options:

- `-e STATEMENT` (repeatable), or a file argument, or `-` for stdin;
- `-s h|s`;
- `--locale=us|europe`, or the `AS_LOCALE` variable: `europe` selects decimal
  comma and "Sunday 2 January 2000 at 0:00:00" dates;
- `AS_BOOT_VOLUME`: the volume name used for HFS paths;
- `--decompile`: print the text of a compiled script, as `osadecompile` does.

A compiled script (`.scpt`) given as the file runs like its source text; see
[docs/SCPT.md](docs/SCPT.md).

## Test

```
python3 tools/corpus.py run build/asrun            # all recorded macOS versions
TOPICS=text,list VERBOSE=1 python3 tools/corpus.py run build/asrun
python3 tools/corpus.py decompile build/asrun      # .scpt text vs osadecompile
SCPT=1 python3 tools/corpus.py run build/asrun     # run the compiled corpus
```

Every case runs in both result modes: `h` is plain osascript, `s` is
`osascript -s s`. A case compares stdout, stderr and the exit status. The
report gives two pass rates, one exact and one with error character ranges
ignored.

To record new expected results, first claim a Mac with
`vd-slot claim macNNN <session> "<reason>"` on the shared host, then run:

```
sh tools/mac-batch.sh user@mac macos26
```

The batch script copies the corpus to a temporary directory on the Mac, runs
every case through osascript, deletes the directory and writes
`corpus/expected/macos26/*.json`. Each `expected/<os>/LOCALE` file names the
regional settings of the recording Mac. The Macs used so far have English
language with a Czech region, so they use a decimal comma and day-month-year
dates.

The corpus holds only pure-language scripts: no GUI, no sound, no
`tell application`, nothing that triggers a privacy prompt.

## Not implemented (phase 1)

These commands are left out:

- Standard Additions commands that need the OS or a GUI: `display dialog`,
  `choose file`, `path to`, `info for`, `read`/`write`, `say`, `beep`,
  `the clipboard`, `system info`, `localized string`, `load script`,
  `store script`, `run script`, `summarize`.
- `do shell script ... with administrator privileges`. It is parsed and then
  ignored.

`whose` / `where` filters build filter references. Values inside the script
cannot resolve them, so getting one fails with error -1728, as osascript does
("Can’t get {1, 2} whose it > 1."); resolving them against application objects
comes with Apple-event dispatch.

These language features are parsed but not yet functional:

- `tell application` and Apple-event dispatch (phase 2d);
- raw `«event»` commands;
- relative specifiers (`item after`);
- `considering application responses`;
- `with timeout` / `with transaction`, which run their bodies unchanged.

Aliases and files are data only.

## Differences between macOS versions

The corpus was recorded on macOS 26.7.3 and on Mac OS X 10.14.4. Both Macs
were set to English with a Czech region. 14 of the 1115 cases print different
results on the two versions (as of the phase 1 corpus):

- **Date format.** 10.14 prints "Sunday, 2 January 2000 at 00:00:00". 26
  prints "Sunday 2 January 2000 at 0:00:00". The format comes from the
  regional data, not from the language. It is selected with
  `--locale=europe-10.14`.
- **Spelling.** 10.14 spells the -128 message "User cancelled." (British).
  26 spells it "User canceled.".
- **Numeric dates out of range.** Both versions read numeric dates in the
  region's field order (day/month/year here), even when the first field looks
  like a year. 26 carries over fields that are out of range, so
  `date "2019-03-04"` is day 2019 of March 2004, which is 9 September 2009.
  10.14 rejects such text with error -30720, and a date literal fails at
  compile time. `--locale=europe-10.14` selects the strict behaviour. Neither
  version reads ISO-8601 text as such. With a 24-hour region, "AM"/"PM" are
  ignored.
- **One error message.** For `{a:1} & {2}`, 10.14 names the item ("Can’t make
  2 into type record."). 26 names the whole list ("Can’t make {2} into type
  record."). The core follows 26.
