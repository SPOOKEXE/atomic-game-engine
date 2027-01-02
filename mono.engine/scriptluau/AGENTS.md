# scriptluau - module invariants

L10, shared. The Luau adapter, and every `lua_State *` in the engine. `script` at
L9 describes what a script may name; this module meets the VM.

## What belongs here

- **In:** code that takes, returns or stores a `lua_State *`, a `lua_CFunction`,
  a registry ref, or Luau bytecode or analysis types.
- **Out:** anything that would compile with no VM present. A neutral function
  defined here is the shape to refuse: `scriptjs` cannot link it. Put it in
  `script`.
- **Never name `scriptjs`.** The adapters have no edge between them and no
  `lateral` entry, so that neither language is the real one. A fact both need
  goes down into `script`, and the choice between them is in `scripthost`.

## The budget is a mark

`Interrupt` increments `Bounds::StepsTaken` and never resets it. Each host entry
moves `Bounds::StepsBase`, and the budget is the difference. `GrantHostEntryBudget`
does this outside `LuauRuntime`.

- **A new host entry that passes safepoints must move the mark.** A tripped
  runtime stays tripped, so an entry that forgets answers with nothing.
- **Never reset the count.** A `pcall` around a runaway loop would then get a new
  budget on each trip, and `Costs()` subtracts two readings of it.

- **Native work spends it too.** The interrupt sees calls and loops, not what one
  library call walks. `LuauBulk.cpp` charges the functions that walk a whole table,
  buffer or string, and the allocator charges large blocks. A new binding that
  loops over a length a script chose calls `SpendLuauSteps` or has a cap.

It counts steps and not time, for the reason in
[`script/AGENTS.md`](../script/AGENTS.md).

## Pairs

Most files have a twin in `scriptjs` (`LuauInput.cpp` and `JsInput.cpp`, and so
on). When you add a member to one, add it to the other. `LuauDebugService.cpp`
has none because QuickJS cannot report a line to break on: see D00106 in
[`DEFERRED.md`](../../docs/DEFERRED.md).

The studio-only service is dispatched by name in `LuauServices.cpp`, because a
`lua_State *` callback on the catalogue row would put Luau in a header `scriptjs`
reads. A second name there needs its own argument.

## VM traps

- `luaL_sandbox` freezes the globals, so whatever writes one runs before it.
  `SetHost` is the exception and unfreezes them for one assignment.
- A C function is guaranteed only `LUA_MINSTACK` slots. Grow the stack before a
  recursive table walk, or a nested table ends in an illegal instruction.
- **A host entry pushes values outside any protected call**, and a push throws when
  a script has filled the heap. A new entry runs its body under `Guarded`.
- **A script holds every thread it queued.** It can close or resume one first, so
  measure `lua_gettop` before a resume that counts on arguments left there.
- `LuauTraceback.cpp`, `LuauBreakpoints.cpp`, `LuauDirect.cpp` and `LuauFrames.hpp`
  alone include the VM's private headers. Check two things when you bump Luau, and
  that `mono.vendor/patches/luau` still finds every opcode that calls a C function. A traceback keeps a
  frame's mark in the high bits of `CallInfo::flags`. A breakpoint writes `LOP_BREAK`
  into `Proto::code` and keeps the true opcode in `Proto::debuginsn`.
- A breakpoint goes into every loaded copy of a line's function, and comes out of all
  of them. Native code cannot carry one, so a chunk with a breakpoint is not compiled
  to native code and does not enter the shared chunk cache.
- `--!optimize`, `--!native` and `@native` set the compiler's level over the one in
  `lua_CompileOptions`, and level 2 inlines. `CompileToBreak` takes them out of a
  chunk that is debugged or profiled.
- Runtimes share byte code (`LuauCode.cpp`), keyed by the text and a settings byte.
  Whatever else `ChunkOptions` or `CompileToBreak` comes to read must enter that
  byte in `CodeOf`, or one runtime loads code made for another.
- A field on a constant global table is resolved once (`GETIMPORT`), so a live
  value there reads as frozen. A service with live properties is a userdata.

## Paths around `__index`

The VM reaches some members without calling a metamethod. Each must answer
exactly what the metamethod would, and nothing in the build checks that.

- **Atoms are method and property names only.** `MethodAtom` (the `useratom`
  callback set in `OpenValues`) numbers the value-type method tables,
  `NeutralInstanceMethods`, `EcsInstanceMethods` and the scriptable properties
  of every class registered when it first runs. Any other string gets -1 and
  keeps the plain path.
- **A `Vector3` is Luau's native vector**, not a userdata. The VM does its
  arithmetic, `==` and `X`/`Y`/`Z` in either case; the one vector metatable
  (set in `OpenValues`) gives `typeof` "Vector3" and the other members. So
  `type(v)` is "vector", a `Vector3` table key is compared by value, and
  `number / Vector3` is answered per component. Read one with `CheckVector3`
  or `lua_isvector`, never by userdata tag. Game chunks compile with
  `Vector3.new` as the vector builtin (`ChunkOptions`).
- **Number and `Vector3` fields of a value type** (`Vector2.X`, `CFrame.Position`,
  `NumberRange.Min`) are given to `InstallDirectAccess` and are read before
  `__index`. A field added to an `__index` with the same name as one of these
  never runs.
- **Direct forms** (`LuauDirect.cpp`) run a value type's methods, fields, operators
  and constructors on the caller's stack slots, as the VM runs `vector.dot`:
  `a:Dot(b)` costs less than half of a binding call. The VM asks the direct form first, and
  the binding when it answers -1. A form must answer what its binding answers to the
  last bit, so both call the same `core` function, and it declines every argument
  list and error that is not the plain case. Add both when you add a member, and a
  row in `engine.scripthost.directcalls`, which compares them. A direct call has no
  binding span. It is not a step of the budget in bytecode, and is one in native code.
- **Native code answers what bytecode answers, to the last bit.** A server and its
  clients build one world and may differ in which they run.
  `mono.vendor/patches/luau/native-code.patch` keeps that true, and
  `engine.scripthost.nativescripts` compares the two: add a row for a new builtin.
  `MayRunNative` leaves out a client that joined a server, since a stranger wrote
  what it runs.
- `LuauNativeVector.cpp` computes the hot members of an annotated `Vector3` in place. When
  `core::Vector3` changes its arithmetic there, change both, or native code answers other bits.
- **Value-type methods** go through `__namecall` by atom. They are listed in
  `DatatypeMethods`, `SplineMethods` and `DateTimeMethods`, and `__index` ends
  with `PushValueMethod`. **Do not push a C function from an `__index`**: it makes
  a closure and looks up a profiler record on every call, some 100 ns for work of
  10. These methods and metamethods have no binding span.
- **Push a value type with `NewTypedUserdata`**, which has the metatable at hand.
  `luaL_getmetatable` hashes the name each time.
- **Instance members** are routed by atom and class (`RouteOf`): a method from
  the shared table, one only the Workspace has, or a property. `__index`, `__newindex` and `__namecall`
  are also the VM's direct entries for the `Instance` tag. A new branch above
  the property or method lookup in `InstanceIndex` or `InstanceNewIndex` (a
  signal, a name with its own meaning) must also be claimed in `NameIsSpecial`,
  or the route answers instead of it.
- **`__namecall` hands its frame to the method** (`ContinueAsCFunction`), so a
  method may still yield and keeps its own binding span. A name with no C
  function behind it is called from inside `__namecall` and cannot yield.

## Tests

`engine.scriptluau.runtime` proves this adapter opens a runtime with nothing but
`scriptluau` linked. Behaviour belongs in `engine.scripthost.*`, beside
JavaScript's answer.
