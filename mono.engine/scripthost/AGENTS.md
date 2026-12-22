# scripthost - module invariants

L11, shared. `MakeRuntime` picks a VM for a `Language`. It is above both adapters
because it is the only code that may name both.

- **Nothing but the switch goes in `src/`.** What both languages share is a
  description with no VM in it, and belongs in `script`.
- **Every program links this module and not an adapter.** A program that linked
  `scriptluau` directly would have chosen a language for the game it loads.
- **`game` and `examples` sit above this** because they call `MakeRuntime`.

## Which suite a test goes in

This is the only place both VMs are in one process, so it holds the cases that
run one script in each language and compare the answers
(`engine.scripthost.*`). That is the default home for scripting behaviour.

A case that needs one VM goes in `engine.scriptluau.runtime` or
`engine.scriptjs.runtime`. The other adapter is not linked there, so an
accidental edge between the two is a link error. Keep those suites thin.
