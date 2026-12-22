# Integrating the AppleScript component into Darling

This describes phase 2a's Darling side: OpenScripting's `OSA*` entry
points, the Component Manager dispatcher of the AppleScript component, and how
the component is built and shipped. Sections 1 to 3 are implemented: Darling's
`openscripting-osa-headers` branch has the headers, the OpenScripting calls and
the `osascript`/`osacompile` tools, and this repository's `darling/` directory
is the component (entry point `darling/entry.cpp`, host `darling/darling_host.cpp`,
resource file written by `darling/component_rsrc.py`). Not done yet: the generic
scripting component, `OSAExecuteEvent`/`OSADoEvent`, `OSACopyID`, script
information, and dialects. [PHASES.md](PHASES.md) has the layering
and the list of calls. The portable component it builds on is `src/osa/`.

## 1. Headers (prepared)

A Darling branch, `openscripting-osa-headers`, replaces
OpenScripting's placeholder prototypes with the documented API. It was written
from two public sources:

- Apple's *Open Scripting Architecture Reference* (2007):
  <https://leopard-adc.pepas.com/documentation/Carbon/Reference/Open_Scripti_Architecture/>;
- *Inside Macintosh: Interapplication Communication*, chapter 10 (1993):
  <https://developer.apple.com/library/archive/documentation/mac/IAC/IAC-422.html>.

The 2007 reference dropped the values of the basic Component Manager
selectors, so those come from the 1993 book.

The new or rewritten headers under `Carbon/OpenScripting/include/OpenScripting`:

| Header | Contents |
|---|---|
| `OSA.h` | types (`OSAID`, `OSAError`), procedure pointers and their inline UPP functions, mode flags, component flags, selectors, `OSAScriptError` and script-information selectors, dialect keys, debugging types; the prototypes of every OSA call |
| `OSAComp.h` | `OSAGetStorageType`, `OSAAddStorageType`, `OSARemoveStorageType` |
| `OSAGeneric.h` | the generic scripting component: its selectors and calls |
| `AppleScript.h` | `kAppleScriptSubtype`, the AppleScript selectors, `ASInit` defaults, source styles, `ASInit`, `ASGetSourceStyleNames`, `ASCopySourceAttributes`, `ASSetSourceAttributes` |
| `ASDebugging.h` | `OSAGet/SetProperty`, `OSAGet/SetHandler`, `OSAGetPropertyNames`, `OSAGetHandlerNames`, `OSAGetSysTerminology`, `OSACopyScriptingDefinition` |
| `ASRegistry.h` | the Apple event codes of the AppleScript language: events, operators, considerations, classes, properties, subroutine parameter keys |

Other changes on the branch:

- **`OpenScripting.h`** includes all of these. It keeps placeholder prototypes
  only for undocumented exports, and for `ASGetSourceStyles`/`ASSetSourceStyles`
  (their style handles come from HIToolbox).
- **Stubs.** The stubs in `OpenScripting.m` now have the documented parameters.
  They return `badComponentInstance` until the entry points below exist.
- **`Carbon.h`** includes the C headers.
- **`AE.h`** gets `kAENoDispatch` and `kAEUseStandardDispatch` (values from the
  Apple Event Manager Reference). `OSA.h` refers to them.
- **Checks.** Syntax-checked with clang as C, C++ and Objective-C for x86_64 and
  i386, together with `Carbon.h` and `OpenScripting.m`. Not built in a Darling
  tree yet.

Choices to confirm:

- **`OSAID` width.** The reference gives `OSAID` as `unsigned long`, which
  predates 64-bit Carbon. The header keeps it 32 bits wide on 64-bit, like the
  other typedefs 64-bit Carbon narrowed. This is an inference and not observed.
- **`kOSAModeDontStoreParent`.** The 1993 book gives 0x4000, the 2007 reference
  0x10000. The header follows 2007.
- **Unknown selectors.** The property and handler calls (`ASDebugging.h`)
  dispatch with selectors in the component-specific range, and neither source
  gives their values. Our OpenScripting and our component can agree on values of
  our own. A third-party OSA component would need Apple's values, so this needs
  a maintainer decision.
- **Header placement.** Each constant is placed by the header the reference
  names next to it. Where that was unclear, the AppleScript language codes went
  to `ASRegistry.h`.

## 2. OpenScripting entry points

Each documented `OSA*` call becomes a dispatcher. It packs its arguments into a
`ComponentParameters` block the way Darling's `Components.h` describes:

- 64-bit: instance in `params[0]`, arguments after it;
- 32-bit: arguments in reverse order, instance last.

The dispatcher then returns `CallComponentDispatch`. One helper builds the
block from a selector and a list of arguments, so each entry point is one line.
No `OSA*` call links the interpreter. That keeps third-party components and
callers of the Component Manager on the same path.

OpenScripting also implements, without a component:

- **The storage-type trailer.** `OSAGetStorageType`, `OSAAddStorageType` and
  `OSARemoveStorageType` work on the 12-byte trailer recorded in
  [SCPT.md](SCPT.md). The AppleScript component reads and writes the same
  trailer ([STORE.md](STORE.md)).
- **Script files.** `OSALoadFile`, `OSAStoreFile`, `OSALoadExecuteFile` and
  `OSADoScriptFile` read or write the data fork (or the `'scpt'` resource of
  older files), then use `OSALoad`/`OSAStore`.
- **String forms.** `OSACopySourceString` and `OSACopyDisplayString` wrap the
  text from `OSAGetSource`/`OSADisplay` in a `CFAttributedString`, without styles
  at first.
- **The generic scripting component** (`'osa '`/`'scpt'`). OpenScripting
  registers it with `RegisterComponent` when it loads. It picks the component for
  stored data from the storage-type trailer, or uses the default component
  (AppleScript). It maps its own IDs to (component instance, ID) pairs, which is
  what `OSAGenericToRealID`/`OSARealToGenericID` expose. Whether it should live
  in OpenScripting or in a component bundle of its own is a question for the
  maintainer.

## 3. The AppleScript component

- **Source.** darling-ascript becomes a Darling submodule
  (`src/external/darling-ascript`, GPL-3.0-or-later like Darling). It is built
  with `AS_DARLING`, so `src/osa/ae.h` takes the real Apple Event Manager from
  CoreServices. The component depends only on CoreServices and CoreFoundation.
- **Bundle.** `AppleScript.component` goes in `/System/Library/Components`. A
  `'thng'` resource gives:
  - type `'osa '`, subtype `'ascr'`, manufacturer `'appl'`;
  - component flags `kOSASupportsCompiling | kOSASupportsGetSource |
    kOSASupportsAECoercion | kOSASupportsAESending | kOSASupportsConvenience |
    kOSASupportsEventHandling`;
  - a `'dlle'` code resource naming the entry point.

  Darling's `ComponentManager` already finds bundles there through this resource.
- **Entry point.** It takes `ComponentParameters` and the instance storage:
  - `kComponentOpenSelect` creates an `AppleScriptComponent` and stores it with
    `SetComponentInstanceStorage`;
  - `kComponentCloseSelect` deletes it;
  - `kComponentCanDoSelect` and `kComponentVersionSelect` answer from the
    selector table;
  - every OSA selector unpacks its arguments with
    `CallComponentFunctionWithStorage` and calls the matching method.
- **Host.** A Darling `Host`:
  - time and time zone from the system;
  - `do shell script` through `posix_spawn` of `/bin/sh`;
  - `log` to standard error, as osascript does;
  - the boot volume name from the file system;
  - the random seed from `arc4random`.

  When the core starts sending Apple events, they go through the component's
  `createAppleEvent`/`sendAppleEvent`, so the send and create procedures apply.
- **Other OSA calls.** `OSAScriptingComponentName`, `OSASetScriptInfo`,
  `OSAGetScriptInfo` and `OSACopyID` are small additions to
  `AppleScriptComponent`. `OSAExecuteEvent`/`OSADoEvent` (calling a script's
  handler for an event) come with Apple event support.
  `OSAStartRecording` and `OSAStopRecording` return `badComponentSelector`.

## 4. Tests in Darling (need a build slot)

1. Build OpenScripting and the component, then install.
2. A guest test in C (cross-compiled per the darling-skills recipe):
   - opens `OpenDefaultComponent('osa ', 'ascr')`;
   - compiles, executes and displays a script;
   - reads `OSAScriptError` after a syntax error and after a run-time error;
   - stores and loads a script;
   - runs `OSALoad` on a `.scpt` from `corpus/scpt`.

   The same test goes through the generic component (`'scpt'`) and through
   `OSAGenericToRealID`.
3. The corpus through the component. An `osascript`-like guest tool built on
   the OSA calls runs `tools/corpus.py`, and the results are compared with the
   Linux `asrun` results.
4. Later phases: `osascript`, `osacompile` and `osadecompile` tools in Darling;
   `NSAppleScript` (Foundation) and OSAKit on the OSA calls.
