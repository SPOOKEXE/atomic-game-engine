# vegetation - module invariants

L8, `shared` tier. Species recipes, the plants grown from them, and which plant
stands where.

## Ownership

- It may link `core`, `ecs`, `parallel`, `scene` and `world`. Not `render`,
  `script`, `replication` or `physics`. How a leaf is lit and which level is drawn
  belong to the renderer and the authored `engine.Vegetation` shader.
- A saved or replicated world holds recipes and never plants. Each machine grows
  its own from them.

## The same plants everywhere

- Which plant stands where, how big it is and how thick its trunk is use integer
  hashes and `+ - * / sqrt` only. A server's trunks stand inside its clients'
  trees because of it, and `sin`, `cos` and `cbrt` differ between C libraries.
  Those are for looks: leaves, bends and colours.
- The module compiles without floating-point contraction. Keep it so.
- A chunk is placed alone. Everything that can reach into it must be inside the
  margin `DemandOf` asks for, or two chunks disagree along their edge.
- Everything random about a plant comes from its site's key. Fork a new stream for
  a new property, because a draw added to an old one changes every plant after it.
- Climate, patches and ground colour are functions of a place in the world, not of
  a position relative to its origin, so moving the origin changes nothing.

## Growing

- Every level of a plant stays inside `PLANT_TRIANGLES` for any recipe
  `ClampSpecies` passes. A new form checks its own budget, and the test that draws
  recipes from the corners of their ranges covers it.
- A coarser level keeps the crown's leaf area by drawing fewer, larger leaves. A
  crown that thins with distance is a bug.
- All values in a vertex are finite and its shares lie in 0 to 1. `PlantBuilder`
  bounds them in one place.

## Recipes

- A recipe is text somebody else may have written. `ReadSpecies` refuses it whole
  or returns numbers in range. A new number is one row in `SpeciesFields`, which
  the reader, the writer, the bounds and the Studio panel all follow.

## Checks

Suites are `engine.vegetation.*`. `just vegetation-fuzz` covers the recipe parser.
