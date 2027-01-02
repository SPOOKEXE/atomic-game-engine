# vegetation - module invariants

L8, `shared` tier. Species recipes, the plants grown from them, and which plant
stands where. [`docs/engine/VEGETATION.md`](../../docs/engine/VEGETATION.md) is the
guide for someone using it.

## Ownership

- It may link `core`, `ecs`, `parallel`, `scene` and `world`. Not `render`,
  `script`, `replication` or `physics`. How a leaf is lit and which level is drawn
  belong to the renderer and, for a plant made with `MakePlant`, the authored
  `engine.Vegetation` shader.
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

## On a planet

- `ChunkKey::Face` is body * 6 + face, and 0 on flat ground. Flat ground takes the old code line
  for line: a test holds a hash of its plants, and it must not change.
- A site's foot is its place at zero height in doubles from the body's middle. Which chunk it is in
  follows from its cell alone, so every asker finds it once.
- Which species stands there follows from lattices of the untouched ground (8 m for what has a
  stem, 1 m for cover, 32 m for climate and water). Edits only take plants away afterwards. A
  choice made on edited ground would move the neighbours of every hole.
- `PlanetWoods` says how trees stand in each biome and where its copses are, for placement and for
  whoever draws woods from afar. Its numbers of cover and crown are measured: a test that
  fails on them after a change of species says the new ones.
- Trees and shrubs go by `PlanetWoods::WoodySharesOf`, grass by the plain shares. A small sum of
  weights alone thins nothing, for the same reason as below.
- `StandOf` thins what stands in groups, never the weights of the species: a place has a score of
  sites, and with half of them gone the ground fills up as before. What gaps take, `SpacingFor`
  gives back inside a group. The thickets are `scene::ThicketAt`, which a shader repeats.
- The colour of leaves is `LeavesOnGround`, for plants and for whoever draws them from afar. From afar a crown is darker
  by its own shade: `CrownLook` tells how much for each species, and `LeaveSeen` how far high trees hide low ones. A
  forest of a wrong colour is mended there, never by biome.
- Trees of one kind stand in groves on a planet. `scene::GroveAt` and `scene::GroveShare` say which kinds a place
  has, by the order of `GrovePlaceOf`. The table of `MakeFarWoods` and `terrain-woods.glsl` go by the same three, so a
  grove keeps its colour where the last tree ends. Change them together.
- `LowPlants` tells grass and shrubs from afar by the same rules as `Placement.cpp`, the damp soil by the water
  (`MoistureBy`) included. What stands only within a metre of the water has a page of its own in the table, for its
  rows are 14 m apart.
- `MakeFarWoods` takes some 50 ms for each planet and 15 more for each kind of tree, which `CrownLook` grows. A worker
  makes the tables of all of them at once and no tick may make one. Each body is drawn by its own table, or without woods until that is there.
- A tree that falls to a neighbour still pushes out others, so a wide `Spacing` with much
  `Abundance` thins the whole wood: giants get a small `Abundance`.
- Invented species follow from the planet's seed, the biome and two numbers of the layer, never from which
  other planets there are. A newcomer takes the `Abundance` of the one it replaces and stands as
  close, crown to crown, or a closed roof opens. It keeps the least `Spacing` of its stratum, so no
  site moves. Each planet has its row of masks in `PlanetSpecies::Biomes`: read it with `BiomesOn`.
- `IndividualsOf` keeps every biome to 26 far pictures or fewer, for the renderer has places for 80. A
  biome with more trees or shrubs needs a look at that number first.
- Thinning by `PlanetAreaAt` keeps density true to area. Never place by u and v without it.

## Growing

- Every level of a plant stays inside `PLANT_TRIANGLES` for any recipe
  `ClampSpecies` passes. A new form checks its own budget, and the test that draws
  recipes from the corners of their ranges covers it.
- A coarser level keeps the crown's leaf area by drawing fewer, larger leaves. A
  crown that thins with distance is a bug.
- Layers of one world share the mesh instances of an individual (`FieldPool::Grown`), by
  the same hash. How far each is drawn is the layer's own and is not in it.
- Worlds of one process share the individuals they stand (`GrownPlants.cpp`), by the
  hash in `Generation::Individuals`. Whatever a plant is grown from must be in that
  hash, or one world gets the plant of another. A layer's settings are not in it.
- They share the tiles of far trees too (`SharedTiles.cpp`), by `Generation::Rules` and the
  tile's place, and each world passes over what another is placing. Whatever a tile follows
  from must be in the rules. What is dug or painted is not, so such ground shares nothing.
- `Trunks.cpp` raises stems, forks, roots and cactus arms for the picture and for `TrunksOf` both,
  so a collider is where the wood is. Change a stem there and nowhere else. It takes the circle it
  turns by: colliders have the even one of `+ - * / sqrt`, and pictures the one of the C library.
- `IndividualOf` changes a recipe by the seed of one plant (`CrownVariation`). `GrowPlant` and
  `TrunksOf` both go through it, or a crown stands on another tree's stem.
- All values in a vertex are finite and its shares lie in 0 to 1. `PlantBuilder`
  bounds them in one place.

## Streaming

- Trunks are colliders, so they stand at `Chunk::RootAt`, which follows from where the
  bodies are and never from when a worker was done: `PUBLISH_TICKS` after the start under a
  body and later further off, and never before `Opens` when the layer had no chunks. What
  arrives sooner waits in `Chunk::Coming`, and nothing starts on those plants again before
  then. What is only looked at comes when it is done.
- A tick waits for the trunks that are due near a body and for nothing else. Batches are
  cut by due tick, so do not put work of two in one.
- On round ground a tick waits for nothing that only a camera is near (`Chunk::Walker`), as one
  flies there at any speed. What stands there also stays when the world's origin moves
  (`CarryOver`), and trunks a character comes near are worked out again for their last bit.
- How far a chunk is comes from `LayerStream`'s `DistanceOf` alone, which also counts the way through the
  mouths of wormholes (`scene::ViewsThroughMouths`). A distance measured to an eye directly drops what is
  seen through a mouth, and it pops in when the eye is through.
- On round ground the chunks of a layer share what stands around them: `RoundStands` keeps patches of sites and of
  plants, and `PlaceRoundChunk` reads them. `PlaceRoundPlants` works a chunk out alone, and both must give the same
  plants to the bit. A new thing one plant asks about another has to be in the reach of `StandReader::Around`, or it
  hangs on which chunk was grown first. `KeptPatches` holds each patch once, however many workers want it, and
  forgets the oldest: too small a limit costs more than having none.
- What the far woods are told was cleared is `LayerStream::ClearedPlaces`, few and wide. The renderer shows the 16
  that look widest, and marks dug ground by itself (`TellMovedGround`).
- A viewer's step measures only the chunks near it (`SurveyNear`). Chunks come and go in
  `Survey`, every `FAR_STEP`. Whatever trunks or cover are decided by must lie in the
  first `Close` places of `Order`.
- Workers get copies: painted ground, recipes, clearings. They look for the sites too,
  in the `ScatterGround` one tick's work shares. Only the owner's thread touches the
  store, and it starts at most a `VegetationBudget` a tick.
- A world with `VegetationOnlookers` draws plants round those eyes and stands trunks
  round its viewers. Who watches must never move a trunk, so rank, reach and budget
  put the chunks near a body first.
- What streaming makes is of a runtime-local class and carries `VegetationRow`. A
  trunk also carries `scene.HostDerived`, which is what lets an authority collide
  with it.
- What is drawn is `scene::FoliageField`s that hold batches and name no generator,
  because a generator runs on the owner's thread. A field belongs to one machine:
  never put a plant in a field that saves or replicates.
- `vegetation.trample` runs in every world and does nothing until a layer or a species asks for
  a trail. What it remembers is `scene::TrampleMemory`, which is the machine's own.
- A region's field stays inside every limit of `FoliageField.hpp`, and a plant left
  out is counted in `VegetationStats::Undrawn`.
- With a `FarDistance` the canopy's trees are drawn from tiles, near ones too, and a
  chunk draws them only until its tile shows (`FarTrees.cpp`). A tree drawn twice for a
  tick cannot be seen and one drawn by nobody can, so a tile shows after its field
  holds it. Trunks are always the chunk's.
- What is kept for tiles is in their field's frame and compared by `Generation::Rules`,
  which leaves the world's zero out. Compare it with `Signature` and every move of the
  origin places half a million trees again.
- `Publisher.cpp` is the only file that knows how a plant reaches the renderer.
- A paint edit dirties the chunks its tiles touch and no others. `PaintWatch.cpp`
  finds them by comparing tiles with the copy it kept.
- Generated ground is asked for by its place in the world, and a site is written down
  from the world's zero. Sampling it at a local position works until the origin moves.
- Digging smooth ground dirties the chunks it reaches. It is no part of a
  `Generation`, or every stroke would grow the whole layer again.

## Recipes

- A recipe is text somebody else may have written. `ReadSpecies` refuses it whole
  or returns numbers in range. A new number is one row in `SpeciesFields`, which
  the reader, the writer, the bounds and the Studio panel all follow.
- `SpeciesLibrary.cpp` holds the older species and `PlanetSpecies.cpp` those that came with
  planets. A flat biome that is older keeps its list, so no saved world grows anything else.
- `Invented.cpp` makes species up out of a built-in one, a `Habit` and the biome's `Climate`. All of
  it is integer hashes and `+ - * / sqrt`, and a test holds a hash of the bits. That hash changes
  when a species it starts from does: set it anew, and look at a sheet of them.

## Checks

Suites are `engine.vegetation.*`. `just vegetation-fuzz` covers the recipe parser
and `just bench suite.engine.vegetation.bench` the cost.
