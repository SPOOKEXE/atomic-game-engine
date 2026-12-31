# water - module invariants

L9, `shared` tier. Waves, bodies of water, buoyancy, levels and shallow water.
[`docs/system-plans/native-water-and-fluid-sim.md`](../../docs/system-plans/native-water-and-fluid-sim.md)
has the decisions and [`docs/engine/WATER.md`](../../docs/engine/WATER.md) is the
guide.

## Ownership

- It may link `core`, `ecs`, `parallel`, `physics`, `scene`, `spatial` and
  `weather`. Not `render`, `graph`, `script`, `effects` or `replication`. Definitions live in
  `scene`, because a server that never steps water still replicates them.
- `script` reaches it laterally to bind methods. Refuse a script type here.
- Weather is read through `WaterWeather.hpp` and nowhere else. Refuse a second
  wind, rain or temperature.

## One surface

- `EvaluateWaves` and `WaterWaves` in `engine-water.glsl` are one function in two
  languages. A change to one without the other is a boat floating beside the
  water. `engine.render.water-waves-gpu` compares them.
- A tick never reads a device value. A picture never writes a row.
- Phases are reduced in double before either side sees them. Refuse a raw time or
  a world-sized coordinate passed to a sine.
- The height is a function of the settings, the seed, the place and `WaterSeconds`, which is
  the server's clock. A replica draws its own toward each word of the server and never sets
  it back for less than `world::CLOCK_JUMP_SECONDS`. Refuse a time that counts from when a machine began.
- A splash is noted with that clock and a place in the world, and `SplashAt` tells the rest.
  Refuse a flash that lasts for a tick of whoever draws it.
- Wind changes amplitudes. Refuse a wavelength, direction or phase that depends on
  weather: the surface would jump when it changes.
- The sum of slopes stays under one. Past it the surface folds and the height over
  a place has more than one answer.

## Round a planet

- `RoundWaveAt` and `RoundWaveAtPlace` in `engine-water-round.glsl` are one function in two languages, and
  `engine.render.water-round-gpu` compares them. Waves are added in the level frame of a place with `EvaluateWaves` or
  `WaterWaves`. Refuse a third sum.
- A wave runs from one point of the ball to its opposite, and `RoundWaveRise` leans the axes apart. With all of them level
  the sea of the equator was furrows. `RoundWaveShare` ends a wave near its two points, where its way has no answer.
- The way round is counted in doubles from the top of the ball. Refuse a float there: its last bit is half a metre of the
  Earth.
- `RoundWater` holds what a sea or lake is, and `LevelAt` lays it as level water under one place. Buoyancy, wetness and
  queries work in that frame. Refuse a second buoyancy for balls.
- A lake at or under the level of the sea is a bay of it: ask `Ball::LakeOver` and not `LakeAt`.
- `scene::PlanetRivers` is the one net of rivers. `PlanetGround::HeightAt` cuts their beds by it, `RoundWater` lays water in
  them by it and `LayRivers` draws them by it. Refuse a second course of a river: water would run beside its bed.
- `RoundMouths` is the one place that knows what a river does to the still water it ends in. `MouthWaterOf` and `WaterMouthAt`
  in `water-mouth.glsl` are one function in two languages, and `engine.render.water-round-gpu` compares them. At
  the crossing the still water has to be the river in all it shows: refuse a look for the river's surface that
  `WaterMouthLook` does not give the sea, for the two are blended there. `ChannelPoint::Over` is metres and never a share: between two
  points a share would thin a steep river out over all of its last stretch.
- `LayRivers` lays a river out as flat water in a window, for `RiverChannels` to cut. Its curve goes by the points of the
  bed with three more between each two, because `RiverChannels` bends otherwise. `engine.water.roundrivers` holds both together.

## Shores

- `EvaluateShore` and `WaterShoreWaves` in `engine-water-shore.glsl` are one function in
  two languages, as `EvaluateWaves` is. The same GPU test compares them.
- While a map takes over, the waves by both maps are added, each by its share. Refuse a mix of
  the places the two shift a wave to: every crest slides across the sea until the fade ends.
- A `ShoreMap` has the same bits on every machine. Its bake uses sums, products, division
  and the square root, and its file is built with `-ffp-contract=off`. Refuse a sine, an
  `exp` or a `pow` there. `engine.water.shore-map` holds a hash of one map.
- Only the authority looks at the ground. Every machine, the authority too, bakes from the
  `WaterTile` rows, and a replica only once it has all that `WaterShore` counts. Refuse a
  bake from ground a client happens to have.
- `ShoreFollowsViewer` is the one exception. That box is another one on every machine, so each
  looks at the ground itself and sends nothing. It stands on a grid laid over the world, in
  whole tiles: refuse a corner taken from a viewer or from local coordinates, or the map would
  slide under the waves and jump when the world's zero moves.
- Looking and sending go by a budget a tick. A tick casts its rays, a task finds the heights
  of the terrain, and the next tick takes them. The bake is a task on a copy of the ground,
  and the map is taken after a number of ticks that only its size decides. Refuse to take
  either when the task happens to be done: machines would differ. Only a box that follows the
  viewer of a machine that draws may, for it differs already.
- Worlds of one process with the same ground and sea at the same place share one
  `ShoreBaking`, found by its whole input. Each still takes the map at its own tick. Refuse a
  key that is only a hash, or one without the place: a new map is how the renderer and the
  spray tell that a box has moved.
- The camera of a world leads its box only where somebody looks through it. A server has one
  too, at the place where the world was made.
- On a machine that draws for nobody a box that follows a player rests, until something that
  moves is low enough for the waves near them or a script asks for the water. Refuse a test
  there of anything a save does not hold.
- The outer cells of a map are the open sea exactly, so the sides of the box never show.
- A map is never changed. The next one takes over by a share, and the fields of the two are
  blended before the surface is worked out once. Refuse a blend of two surfaces: between two
  phases it lies flat, and a boat drops into it.
- With `ShoreWaves` off nothing of this runs, and `At` is what it was.
- `ShoreMap::Walls` holds one more part of the bake, after the headings: near broad steep land the
  long waves come square off its line and are thrown back. Height, splash and foam all read the
  water at the wall, so they keep one phase. Refuse a splash or a foam with a clock of its own.
- Walls share one phase over the world, `Wave::FacedPhase`, and no direction of the wind. Refuse
  the phase of the open sea there: its waves cross a cliff, and each metre is struck by itself.
- The highest waves carry the energy of all long ones at a wall. Refuse equal shares: waves of
  nearly one length cancel for many seconds, and nothing strikes.

## Rivers

- `RiverChannels` never changes once made, and holds the only cross-sections there
  are. The renderer and `At` read the same ones. Refuse a second way to make them.
- The line through the points is `core::CatmullRomPoint` in plan, and height, width
  and depth run straight between two points by the same share. Whoever digs a bed
  uses the same. With heights in the curve a fall runs out past its foot and back.
- Only the surface of a fall leaves that line. It follows the arc of falling water,
  which is over the straight line everywhere, so a bed dug on the line stays behind it.
- Water sinks toward the lip of a fall by `ChannelSection::Dip`, most in the middle and
  not at all at the banks. `At` and `water-surface.vert` take it off in the same way.
  `Centre` and `Depth` stay as they came, so what goes over the edge in a second is still
  `Speed` times `Depth`.
- `Way`, `Fallen`, `Luck`, `Foam` and `Dip` are the same in both pieces that share a cross-section.
  Refuse one that is counted from the start of a piece.
- A piece makes its sections when it is first asked, on any thread. They depend on
  the points alone, so two threads that make them at once make the same. Refuse
  anything there that depends on who asked, when, or on the length of the whole.
- A stream that ends in a larger one names the point it meets in `RiverStretch::Into`, and
  comes before it. The renderer draws them from the last up and fades the stream out
  between the larger one's banks. Refuse another order.
- `CompileWater` keeps a river's channels in `water.State` until its points or its
  `Level` change. Points are kept from a zero in whole metres, so a world whose own
  zero moves finds the same river again.

## Blocks and painted water

- A `Box` body and painted water have an underside, so `At` answers with the span the place
  is in, or the first one under it. Refuse code that takes everything under a surface for water.
- One compiled body with `Painted` holds all painted water of a world, and the rivers of the
  ground are a body beside it. Its volume is a `TerrainSnapshot` whose inside is water, kept by
  `scene`. Refuse a second store of it here.
- It does not run, rise or drain. `Level`, `AddWater` and rain leave it alone.

## Pushing

- Pushes go through `physics::PushBody`, once for each assembly. Refuse a push per
  part: welds would share it out a tick late and the boat would shiver.
- Drag and stiffness are integrated implicitly. Refuse an explicit force, however
  small the step: a body of one kilogram and one cubic metre leaves the lake.
- Only the authority pushes and moves levels. `Store::AdoptOnly` is the test.
- Bodies are pushed in entity order. The hash map of loads is looked up and never
  walked.
- A sleeping floater still counts toward `Displaced`, or a lake would drop as its
  boats settled and wake them again.

## Shallow water

- `StepShallow` and `water-simulate.comp` are one scheme in two languages, and
  `engine.render.water-cells-gpu` compares them. `PieceOf`, `MoundOf` and `PourOf`
  are shared through the header so that the shader is handed numbers and works
  none of them out.
- Rain and soaking go in as lumps of at least 0.02 mm. Refuse adding a tick's rain
  to a cell: beside a metre of water a float loses it.
- A held cell belongs to a lake or a river. Its water is never counted as the
  region's, and what flows out of it is paid through `WaterLedger`.
- A floater's mound is wider than the floater and holds a third of what it pushes
  aside. At its true size crates in a pool drive each other's bobbing for ever.
- Ground is `Simulated`-free colliders seen from above. Refuse a loose part as
  ground: the water would push it and stand on it at once.
- `water.Regions` is saved whole and never sent. `WaterTile` rows are sent, and
  only the step makes them.
- A saved region with a number that is none is refused. One NaN spreads to every
  cell, and leaves through `WaterLedger` as a lake's level on every machine.
  `just water-fuzz` covers the reader and one step of what it takes.

## Spray

- `SprayCollector` belongs to a machine that draws. Refuse one on a server, and refuse
  a particle type here: `water` does not link `effects`.
- It moves nothing and is read by nothing that moves. Its sources may differ from one
  machine to the next.
- A strike is found by how fast the water rises at the face and by the way the wave
  runs a little further out. The forward speed at the face is no test: it is a quarter
  of a period off where a wall stands.
- A new wave has to grow from its low point. Without that the tail of one wave counts
  as the next.
- `ShoreMap::Sheet` says how steep the ground is and misses rocks a cell or two wide.
  Depth of water close in front of the still line finds both.
- `Asked` stays zero for a calm pond and a slow river. The tests hold it to that,
  because `Spray` is 1 for every body.

## Not here

Swimming, which is `script`'s `CharacterController` and its Luau `Motor`: they ask `TickWater` and
`PreparedWater`. Water carried inside a moving body.
