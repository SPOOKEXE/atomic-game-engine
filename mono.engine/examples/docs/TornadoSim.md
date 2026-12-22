# TornadoSim

`TornadoSim.aworld` is a tornado the engine computes and the world dresses. Its panel changes the storm while it runs.

## What the world authors

| Instance | Where | Job |
| --- | --- | --- |
| `Tornado Weather`, a `WeatherCompute` | `Lighting` | Air, rain and the clock everything else follows |
| `Tornado Vortex`, a `WeatherVortex` | under the weather | The tornado: energy, size, speeds, path and lifecycle |
| `Tornado Anvil Cloud Deck`, a `CloudCompute` | `Lighting` | Draws the weather's cloud out to the horizon |
| `Tornado Funnel`, `Tornado Dust Skirt`, two `Volume`s | `Storm` | Cloud and dust of the vortex, read at every point |
| `TornadoParticles`, a `GpuParticleField` | `Storm` | Cloud, rain and debris specks carried by the vortex |
| `Tornado Rain`, a `GpuParticleField` | `Storm` | The look of the weather's rain round the camera |
| `Tornado Debris`, a `PhysicalParticleField` | `Storm` | Wreckage that hits the ground and the buildings |

Each visual names its `Source`, so nothing is copied from the storm into them. The foot of the tornado is a function of the weather's clock. The server writes the vortex only when a control changes it.

`Tornado Debris` sits one core radius from the foot. The air at the foot itself is still and carries no debris.

## What the scripts do

`StormControls` holds the EF and Q presets, the bounds and labels of the panel, and which instance owns each value. Its keys are the property names of `WeatherVortex`, and `PrecipitationRate` of the weather.

`StormRules` holds what wind does to things: drag, wear on joints, bend of trees, sight and damage bands. It defines `Tornado.Response`, `Tornado.Link` and `Tornado.Vegetation` with `World:DefineComponent`.

`TornadoServer` checks each request from the panel and sets properties. Every heartbeat it calls `SampleVortex` once for each part that answers the wind. A change of course moves `OriginMetres` too, so the foot stays where it is and turns. `OriginSeconds` stays the birth of the storm: the lifecycle and the lightning count from it, and RESET sets it to now.

`TornadoClient` owns the panel, camera, sound, lightning and distant scenery. It samples the replicated vortex for its readouts.

PAUSE pauses the weather, which stops the storm and its clock. COND, RAIN and DUST switch the matching volume, rain and particle group together. FUNNEL shows the cloud alone and hides the deck. The particle controls ask for 262K to 50M.

## Checks

`test_examples "[tornado]"` runs the two shared modules. `test_client "[tornado]"` runs the whole world and presses the panel. `test_studio "[tornado]"` runs server and client apart.

The wind itself is checked by the engine's `WeatherVortex` tests, not here.

Play it with `client --game mono.engine/examples/assets/worlds/TornadoSim.aworld`.
