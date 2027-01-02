# scriptjs - module invariants

L10, shared. The QuickJS adapter, and every `JSContext *` in the engine. Read
[`scriptluau/AGENTS.md`](../scriptluau/AGENTS.md) first: its rules on what belongs
in an adapter, on not naming the other one, on pairs and on the budget mark apply
here too.

## The microtask queue belongs to the host

- Reactions run only in `DrainJobs`, at a point the engine chooses. A VM that
  owned its event loop would resolve promises where nobody chose, which is a
  desync.
- **The drain is bounded by `RuntimeLimits::JobBudget`, not by the step budget.**
  A reaction may queue a reaction, and a small job is a safepoint or two, so a
  storm of them hardly moves the step count.
- **The bound is a count and never a deadline**, so that `just determinism` and
  `just replay-check` do not depend on the machine.
- Past the bound the script gets an ordinary error through `LastError`. The queue
  stays where it is, because QuickJS has no call that clears it, and the next
  drain takes at most another `JobBudget`.

## Other traps

- **A step is a safepoint, as in Luau.** QuickJS polls once in
  `JS_INTERRUPT_COUNTER_INIT` of them, so `Interrupt` adds that many. Native loops
  count through `mono.vendor/patches/quickjs`, and large allocations through
  `ChargeAllocation`. A new binding that loops over a length a script chose, and
  calls nothing, needs a cap.
- **Build a result with `DefineJsField` and `DefineJsItem`, never `JS_SetProperty*`.**
  A set runs a setter a script left on `Object.prototype`, in the middle of a
  binding that holds a pointer into the store.
- **`BigInt` is left out.** `JS_AddIntrinsicBigInt` on a raw context leaves an
  object alive and `JS_FreeRuntime` asserts on teardown. Check the teardown again
  before you add it. `JavaScriptRuntime.cpp` lists the other intrinsics and why.
- **`mono.build/quickjs/QuickJsFrames.c` is what builds `quickjs.c`**, to read call
  frames. It keeps a mark in the high half of a frame's function tag, so check it
  when you bump QuickJS.
- **QuickJS reports an error by returning.** A `ScriptCall` reader throws a C++
  type that the trampoline catches, and nothing may escape that frame: its caller
  is C.
- **A `.ts` scene is transpiled before it gets here**, so QuickJS line numbers are
  lines of generated code. `MapStackFrames` in `SourceMap.cpp` maps them back, and
  is why this module links a JSON parser.

## Tests

`engine.scriptjs.runtime` proves this adapter opens a runtime with nothing but
`scriptjs` linked. `engine.scriptjs.sourcemap` covers source maps. All other
behaviour belongs in `engine.scripthost.*`, beside Luau's answer.
