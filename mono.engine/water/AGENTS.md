# water - module invariants

L9, `shared` tier. Waves, bodies of water, buoyancy, levels and shallow water.
[`docs/system-plans/native-water-and-fluid-sim.md`](../../docs/system-plans/native-water-and-fluid-sim.md)
has the decisions and [`docs/engine/WATER.md`](../../docs/engine/WATER.md) is the
guide.

## Ownership

- It may link `core`, `ecs`, `parallel`, `physics`, `scene` and `weather`. Not
  `render`, `graph`, `script`, `effects` or `replication`. Definitions live in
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
- Wind changes amplitudes. Refuse a wavelength, direction or phase that depends on
  weather: the surface would jump when it changes.
- The sum of slopes stays under one. Past it the surface folds and the height over
  a place has more than one answer.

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

## Not here

Swimming, and water carried inside a moving body.
