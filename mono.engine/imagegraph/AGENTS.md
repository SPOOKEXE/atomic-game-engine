# imagegraph - module invariants

L9, `shared` tier. The authored image graph and deterministic CPU evaluator.

## Core and graphcore own separate parts of compilation

This module links `Engine::core`, `Engine::graphcore` and `Engine::ang`.
Graphcore supplies only pure, bounded topology compilation at L2. Evaluation
runs the needed nodes through an `ang::Runner`: one definition per document
node whose Evaluate is that node's CPU kernel, with the retained-image limit as
the runner budget. The kernels and the document reader stay here. Imagegraph owns its durable text
identifiers, typed authored values, image schema checks, domain diagnostics,
and device-independent CPU evaluation. It does not own files, decoders, a UI,
jobs, renderer objects, GPU memory or pixels beyond the lifetime of one bounded
evaluation result.

The document is the authored truth. Compile plans and pixels are derived. Any
live parameters shared across worlds belong in ECS components at their owner,
not in private persistent vectors here. IDs that survive serialization are
text, never `core::Name::Id()`.

## Budgets are part of the public behavior

Document counts, dimensions and output bytes have fixed limits. Check them
before allocation or graph traversal, and report a diagnostic with durable
node and port text. Evaluation is pure for a document and selected output. It
uses no wall clock, ambient randomness or renderer state.

## A node kind says which channels it repeats

`Channels.cpp` finds the channels each node's image repeats, and the GPU host stores
only the rest. A kind it does not name keeps four. Add a new or changed kind there and to
the random graphs in `tests/Channels.cpp`: a channel claimed equal that is not loses its
pixels on the GPU only.

## Keep execution out of this module

GPU evaluation lives in `render`; editor interaction belongs in Studio;
asset decoding and file access belong in host adapters. Do not add a dependency
up the layer stack to make one of those paths convenient.
