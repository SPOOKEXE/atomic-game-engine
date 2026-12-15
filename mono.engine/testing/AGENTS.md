# testing - module invariants

L3, shared. Scenario observations and checks for tests. It links `core` and
`parallel` only: no store, world, renderer, authority, product or assertion
framework belongs here. Usage is in [`docs/SCENARIOS.md`](docs/SCENARIOS.md).

- **Payloads are owned.** The adapter runs the real runtime loop and publishes
  after its own completion barrier. A payload holds copied values and owned
  buffers, never a borrowed span, live handle or mutation callback. The C++ type
  cannot enforce this, and const publication does not repair a hidden alias, so
  it is a review rule.
- **Each check owns its indexed result.** Dispatch joins before the owner
  advances or destroys its runtime. A check never calls an assertion framework or
  changes shared state, and nothing here starts or stops the host's job pool.
- **A required hook needs positive evidence.** A missing, incomplete or lost
  observation fails the checks that depend on it.
- **Retention is bounded** by sample count and by owned payload bytes. Overflow
  never passes silently.
- **A key names every runtime and observation choice** with stable values. Reuse
  of a cached report needs the whole key and matching check and budget
  declarations. The cache keeps completed reports, never worlds or images.
- **Cancellation and deadlines are cooperative**, at owner checkpoints. Do not
  add a detached worker to preempt a blocked native driver: it cannot be done
  safely.
