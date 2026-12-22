# Integration plan (phases 2 to 5)

This plan follows AGENTS.md section 2: each piece goes into the Darling layer
where it lives on macOS, and is built through the interfaces of the layer below
it. It uses public headers, public documentation and black-box behaviour only.
The `nm -m` symbol metadata of shipped binaries may be used to confirm which
library exports what.

## Layering on macOS (from public documentation and headers)

```
osascript / osacompile / Script Editor        (tools, apps)
NSAppleScript (Foundation), OSAKit, ScriptingBridge
OpenScripting.framework (Carbon)   OSA API: OSACompile, OSAExecute, ...
  -> the AppleScript component     ('osa ' component, subtype 'ascr')
     -> Apple Event Manager (AE.framework in CoreServices): AEDesc, AESend
     -> Component Manager (CarbonCore)
     -> scripting additions (.osax bundles) loaded by the component
```

The OSA documentation describes scripting components as Component Manager
components of type `kOSAComponentType`. The AppleScript component has subtype
`kAppleScriptSubtype`. OpenScripting dispatches the generic `OSA*` calls to the
component selected by a script ID or by the generic scripting component.
NSAppleScript is documented as a Foundation class on top of this API.

In Darling the matching pieces already exist:

| macOS piece | Darling location |
|---|---|
| AE descriptors and events | `src/frameworks/CoreServices/src/AE` |
| Component Manager | `src/frameworks/CoreServices/src/CarbonCore/Components.cpp` |
| `OSA*` entry points (stubs) | `src/frameworks/Carbon/OpenScripting` |
| NSAppleScript | `src/external/foundation/src/NSAppleScript.m` |
| OSAKit, ScriptingBridge | `src/frameworks/OSAKit`, `src/frameworks/ScriptingBridge` |

## 2a. The AppleScript OSA component

**Layer:** a component registered with Darling's Component Manager and shipped
the way the macOS one is: an `AppleScript.component` bundle under
`/System/Library/Components`. Its code is this repository's core, linked as a
static library.

OpenScripting (Carbon) gets real implementations of the generic `OSA*` calls.
Each call dispatches through the Component Manager (`CallComponentDispatch`,
selectors from `OSAComp.h`/`OSA.h`). OpenScripting must not link the
interpreter directly. That way third-party OSA components (JavaScript for
Automation, AppleScriptObjC) and `OSASetActiveProc`-style hooks keep their
interposition points.

**Status.** `src/osa/` holds the component's portable part and builds on Linux.
`AppleScriptComponent` implements:

- compiling and running: `OSACompile` (recompiling into an existing ID,
  `kOSAModeCompileIntoContext`, `kOSAModeAugmentContext`, `kOSAModePreventGetSource`),
  `OSAExecute` with or without a context, `OSACompileExecute`, `OSADispose`,
  `OSAMakeContext`;
- results and errors: `OSADisplay`, `OSAGetSource`, and `OSAScriptError` with all
  the selectors listed below plus `kOSAErrorPartialResult` and `kOSAErrorApp`;
- descriptors: `OSACoerceFromDesc`, `OSACoerceToDesc`;
- properties and handlers: `OSAGetProperty`, `OSASetProperty`,
  `OSAGetPropertyNames`, `OSAGetHandler`, `OSASetHandler`, `OSAGetHandlerNames`.
  Script names are text; `text item delimiters` and `name` can also be addressed
  by code. `kOSAModeDontDefine` is honoured.
- storage: `OSAStore` writes our stored form (source plus persistent variables,
  [STORE.md](STORE.md)), and `OSALoad` reads it as well as `.scpt` data and
  source text;
- hooks: `OSASetActiveProc`/`OSAGetActiveProc` (the active procedure is called
  periodically while a script runs, and an error from it stops the script),
  `OSASetSendProc`/`OSAGetSendProc` and `OSASetCreateProc`/`OSAGetCreateProc`
  (defaults `AESend` and `AECreateAppleEvent`; a null procedure restores the
  default). The core does not send Apple events yet. When it does, every event
  goes through `createAppleEvent`/`sendAppleEvent`.

`src/osa/aedesc.*` is the converter. The component is written against the Apple
Event Manager functions only, so inside Darling it builds against CoreServices
(`AS_DARLING`). On Linux, `tests/ae_memory.cpp` stands in for those functions,
and `osa_test` (ctest `osa`) covers the calls. STORE.md lists the choices made
where the OSA documentation leaves room.

Script objects refer to each other in cycles. When IDs are disposed, the
component clears the links of script objects no remaining ID reaches.

Still to do:

- `OSAExecuteEvent`/`OSADoEvent`;
- `OSASetResumeDispatchProc`;
- the Component Manager dispatcher and OpenScripting's `OSA*` entry points (the
  Darling side; the prototypes come from the documented `OSA.h`/`OSAComp.h`).

Object specifiers, script objects and handlers have no descriptor form yet, so
`OSACoerceToDesc` returns `errOSACantCoerce` for them.

The component implements these calls:

- `OSACompile`, `OSAExecute`, `OSACompileExecute`, `OSAExecuteEvent`,
  `OSADoEvent`: script IDs map to compiled `ScriptDef`/`ScriptObject` pairs,
  and results are new script IDs.
- `OSADisplay`, `OSACopyDisplayString`, `OSAGetSource`/`OSACopySourceString`:
  `humanForm`/`sourceForm` turned into `typeUnicodeText` descriptors.
  `kOSAModeDisplayForHumans` selects the human form.
- `OSAScriptError` with `kOSAErrorNumber`, `kOSAErrorMessage`,
  `kOSAErrorBriefMessage`, `kOSAErrorRange` (a record with `keyOSASourceStart`
  and `keyOSASourceEnd`), `kOSAErrorOffendingObject` and `kOSAErrorExpectedType`.
  These are fed from `ScriptError`, whose `from`/`to` fields already exist.
- `OSACoerceFromDesc`/`OSACoerceToDesc`: a `Value <-> AEDesc` converter, one
  case per row of the value-type table in the README. Lists and records go
  through `AECreateList`/`AEPutDesc`. User record labels go into the `usrf`
  list, and object specifiers become `typeObjectSpecifier`.
- `OSASetProperty`/`OSAGetProperty` (`text item delimiters`, script
  properties), `OSASetHandler`/`OSAGetHandler`, `OSAGetHandlerNames`,
  `OSAGetPropertyNames`.
- `OSALoad`/`OSAStore`, `OSALoadFile`/`OSAStoreFile`: see the `.scpt` question
  below.
- `OSASetActiveProc`, `OSASetSendProc`/`OSASetCreateProc`,
  `OSASetResumeDispatchProc`. Every outgoing Apple event goes through the send
  procedure, which defaults to `AESend`. Hosts that install their own get the
  documented hook.

**Compiled scripts (`.scpt`).** The binary format of compiled AppleScript is
not documented, and reverse-engineering it from AppleScript.component is
forbidden. What is needed:

1. *Our own* format first, for `OSAStore`/`OSALoad` round trips within Darling.
   It is a `typeScript` descriptor holding a versioned container with the
   source text and the persistent property values serialised as AEDescs.
   Source plus properties is enough to recompile on load. This keeps
   persistent properties working across runs, which the language guide
   describes.
2. Reading `.scpt` files produced on macOS. Many scripts and apps ship only a
   compiled script. Two legitimate routes:
   - *Documented container.* The data fork of a `.scpt` is the stored
     `typeScript` data, and the resource-fork/`scpt` resource history is
     described in the OSA docs and Inside Macintosh: Interapplication
     Communication. That gives the outer layer only.
   - *Black-box observation of the inner layer.* Compile small, controlled
     scripts with `osacompile` on a real Mac. Diff the outputs as one literal,
     one property or one handler changes at a time, and write down the
     observed layout as a behavioural specification, with test files produced
     by `osacompile`. This is observation of output data, not inspection of
     Apple code, but it is close to the line, so **maintainer approval is
     needed before starting**. Until then, a script saved as run-only or
     compiled on macOS fails with a clear error. Text scripts (`.applescript`)
     work.

## 2b. osascript and osacompile

**Layer:** command-line tools in Darling's tool tree, built on OpenScripting
only, as on macOS. They are thin. `osascript` handles:

- options: `-e`, `-l language` (`OSAComponentInstance` by name), `-s`
  (`h`/`s`/`e`/`o`), `-i` (interactive);
- arguments to the run handler (`OSAExecuteEvent` with an `aevtoapp` event
  carrying a list);
- reading `.scpt` versus text files.

`osacompile` covers `-o`, `-x` (run-only), `-s`/`-u` (stay-open/startup
screen applets: only the script part at first) and `-l`. The `asrun` driver
already matches osascript's output and error format, so the corpus runs
unchanged against the real tool inside Darling. That is the acceptance test.

## 2c. NSAppleScript, OSAKit, the Cocoa scripting bridge

- **NSAppleScript** (Foundation, `src/external/foundation`). It is implemented
  on OpenScripting through `OSACompile`/`OSAExecute`/`OSAScriptError`. Error
  dictionaries use the documented `NSAppleScriptError*` keys, built from the
  `kOSAError*` values. `executeAppleEvent:error:` maps to `OSAExecuteEvent`,
  and results are wrapped as `NSAppleEventDescriptor`. Foundation must not
  call into the component directly.
- **OSAKit** (`OSAScript`, `OSALanguage`) wraps the same OSA calls.
- **Cocoa scripting** (the receiving side: `NSScriptCommand`, `.sdef`
  handling in AppKit/Foundation) is independent of the interpreter. It belongs
  to the Apple Event handler side of Foundation and AppKit. It matters for 2d,
  because scripts can only talk to Darling apps that install those handlers.
- **ScriptingBridge** sends Apple events directly through AE and does not need
  the interpreter.

## 2d. Apple events to other applications (`tell application`)

**Layer:** the component builds events with `AECreateAppleEvent` and sends them
through the OSA send procedure, which defaults to `AESend` in Darling's AE
code. Targeting and delivery belong to AE and launchd/LaunchServices, not to
the interpreter:

- `application "Name"` and `application id "bundle.id"` resolve to a target
  through LaunchServices (`typeApplicationBundleID`), launching the app if
  needed, as documented for `tell`.
- The terminology of an app's dictionary (`.sdef`, `aete`) is read at compile
  time with `OSACopyScriptingDefinition`, so the parser can turn terms into
  event/class/property codes. The parser needs a terminology-lookup callback
  for this, which gets `using terms from` its real meaning. Until then raw
  `«event»`/`«class»` forms work, because they need no dictionary.
- Element/property access on application objects builds `typeObjectSpecifier`
  descriptors. `RefData` already models the forms (index, range, every,
  property, id, name, middle, some). `whose` filters become `formTest`
  specifiers, which the target app evaluates.
- `considering application responses`, `with timeout` and `with transaction`
  map to `kAEWaitReply`/`kAENoReply`, the AESend timeout and the transaction
  ID attribute.
- Errors from the target app come back in the reply's `keyErrorNumber` and
  `keyErrorString` and are raised as `ScriptError`.

Whether Darling's AE layer delivers between processes yet (through launchd
Mach ports) is a prerequisite to check in AE. It is not something to work
around in the component.

## 2e. Scripting additions

**Layer:** loaded by the AppleScript component. They are `.osax` bundles in the
documented ScriptingAdditions folders, with an `.sdef`/`aete` and Apple-event
handlers. The documented mechanism is that commands not handled by the target
are tried against the installed additions.

- Darling ships its own `StandardAdditions.osax`. The phase 1 built-ins move
  there as event handlers: `round`, `random number`, `offset`, `ASCII
  character/number`, `current date`, `time to GMT`, `do shell script`.
  Commands with UI, such as `display dialog` and `choose file`, are built on
  AppKit inside the addition, as on macOS.
- The core keeps calling them through the Host interface. The component's Host
  implementation dispatches an Apple event with the documented event codes
  (for example `«event sysoexec»` for `do shell script`) to the in-process
  additions, so third-party `.osax` bundles hook in the same way.
- Since macOS 10.14 third-party additions are restricted. Darling stays
  permissive and loads them (compatibility over enforcement).

## Order of work

1. 2a, executing source text only: the component, the `Value <-> AEDesc`
   converter, and the OpenScripting dispatch. Then 2b `osascript`, with the
   corpus as its acceptance test inside Darling.
2. 2c NSAppleScript/OSAKit on top.
3. 2e StandardAdditions as an `.osax`.
4. 2d application events, once AE delivery between processes works.
5. Our own `.scpt` storage. Reading macOS `.scpt` files waits for maintainer
   approval.
