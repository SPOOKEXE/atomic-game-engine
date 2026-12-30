
# Demos

## Information

These are built-in demo projects that are available to all users under the dropdown.

<img src="../assets/demos/built-in-demo-dropdown-list.png" width="500px">

Each is one folder of [builtin_demos](../builtin_demos/README.md), with its script,
its assets and its modules. In Studio, open the `Demos` menu. In the client, pass the path:
`just run --script builtin_demos/Cloth/Cloth.luau`. Each script
starts with a comment that says what it shows and how to run it.

A demo that can start in several ways reads attributes of its script. Give them to the client,
the server or Studio with `--flag demo.attributes=NAME=VALUE,NAME=VALUE`.

## Demo list

| Demo | What it shows |
|---|---|
| `Playground`, `Slide`, `Workshop` | First scenes: a character world, a physics park, meshes and images made in Luau. |
| `Rings` | A cyclone of 512 blocks that a script turns over a well with no bottom. The well and the frame in the air are two mouths of one wormhole, so you look down on the cyclone from above, again and again, and glowing cubes fall for ever. The burning blocks light the floor and pillars with traced light. `demo.attributes=Stage=false` leaves only the blocks. |
| `ContactRules` | What parts touch and who hears of it: a conveyor, a hazard trigger, balls that ignore their launcher, a one-way platform and batched queries. |
| `CollisionModes` | `CollisionDetection` side by side: the same fast shots at a thin pane, and a ball that rallies along the ground twice a step, as `Discrete`, `Swept` and `Continuous`. |
| `MidairCollision` | Two fast bodies that meet in midair, at 50 to 3200 metres a second: head on, crossing, grazing, missing by 5 mm and a bullet through a plate, with the error in point, time, speed and momentum for every collision mode. |
| `Demolition` | Things that come apart: a wall bricks are knocked out of, a tower cut at its foot, a shelf overloaded by crates, a rope that snaps. |
| `Rubble` | Debris simulated on the device that draws it: loads of bricks, pebbles, pipes and rocks land on a ramp, a hollow made of triangles and a sliding lift, are blasted about and swept clean. |
| `DrivingRange` | A car to walk up to and drive, a car that a script drives round a circle, and people who fall limp where a car reaches them and stand up again. |
| `Rally` | A rally car to drive on a wet road of seven kilometres through a northern wood: four tyres that grip, slide and lock, an automatic box of six gears, a handbrake to throw the tail round, and cockpit, chase and bonnet views. Road, plants, car, cabin, rain and sound are made by scripts. Each player drives alone: on a server the cars of the others are not shown. |
| `BouncedLight` | A house with one window and one door, whose rooms are lit by what the sun leaves on the floor and the walls hand on: a red wall tints the floor, a glowing panel lights the green back room. That light was baked in Studio into a `LightProbeVolume`, and a ball that rolls in from the garden takes it on as it goes. A panel lights the same rooms in five ways: flat, by the picture alone, baked, ray traced and path traced. Key R goes back and forth between baked and ray traced. |
| `LightScattering` | A beach under a low sun whose sand glitters grain by grain, balls of beaten gold, snow, wax and glitter paint, a leaf with the shadows of bars showing through it, clouds with glowing edges, and small clouds lit from inside by drifting lamps. Waves leave the sand shining until it dries, and three slabs show water that is wiped and dries, fresh oil and old oil. In the shallows waves throw a net of sunlight on the bed, and L makes it a drawn picture of lines or lines under the real waves. N turns it into a winter's night: the shore lies under snow, flakes fall and an aurora hangs over the sea. A tank of water with coloured panes lets the sun through, and a ring of stones under the sea holds a mouth that shows the beach. Keys 1 to 9, T and M go to a view, X turns all scattering off and on. See [the guide](engine/LIGHT_SCATTERING.md). |
| `Materials` | An open temple at dusk whose surfaces are all made while it runs: stone orbs of live images, a shader written in Luau, one dissolve graph worn by two crates that burn in their own colours, and Image Composer graphs. Behind two doorways lie a room of glass and metal in traced light and a room with one ball at four levels of detail. |
| `Particles` | A night fair: foxes that tumble as flipbooks, stalls of beams, trails and emitter shapes, a wheel and a field of fireflies. One doorway opens on a winter night, another on a mountain that throws fire, and snow and sparks are seen through them. |
| `Magic` | Five posts throw spells across generated ground, and each blast digs a crater. A gate by the arena shows it from the air, with its spells, smoke and craters. |
| `Planet` | Aurelia, a round world of 1,000 km radius with seas, chains of mountains and climates from a baked map, finer ground from its seed, and nothing to load on the way down. F flies from 2,000 km up to under 100 m over a coast, along the ground and into the mountains, and out to space again, the same way each time: use it to look at levels of detail and to compare frame times. Space stops the flight and lets it go on. Keys 1 to 8 look at the ball from its eight sides, and 0 stands you on the ground below. The attributes `View=Flight`, `Second` and `Held` start it anywhere on the way, such as `demo.attributes=View=Flight,Second=38,Held=true`. `Map=noise` is a ball without the map. |
| `Terrain` | Endless terrain. |
| `Lighting` | Six places to look at light, one at a time, with a panel to change how it is made: a colour room whose red and green walls light its white boxes, a mirror room with things that only the mirror shows, a sunlit courtyard, a neon hall of mirrors and glass, a causeway at dusk with haze, clouds and 512 lanterns, and a field of 512 lamps and 256 clouds of fog for load. The panel chooses the scene and the light mode, from raster to path traced, and sets shadows, bounced light, reflections, glass, rays, resolution, upscaler, exposure, sun, fog and lamps. `Print settings` writes them to the log as Luau to paste. The attributes `Scene`, `Panel` and any setting of the panel start it as a test or a benchmark wants it, such as `demo.attributes=Scene=NeonHall,Panel=false`. `MirrorRoom.pipeline` draws the mirror room with the reference path tracer. |
| `Island` | A green island 120 kilometres across in the sea, seen from the edge of a pond to the horizon: smooth ground from a recipe, layers of grass, wood floor, rock and sand, rivers and creeks from the mountains to the sea with falls and ponds, a mixed wood that a `VegetationLayer` grows round you with its trees standing one by one for four kilometres, a canopy on the ground where they end, and haze over the far mountains. Keys 1 to 9 go to fixed views, F flies the same way over the land each time, and 0 goes back to walking: use them to compare pictures and frame times. `docs/engine/SMOOTH_TERRAIN.md` says how to get its materials. |
| `WildForest` | Nineteen square kilometres of wooded hills that end in the sea: beech halls behind an oak edge, meadows, creeks in the valley floors, and a forest floor of litter, ferns and sorrel. In one valley six falls come over a curved wall of rock, with clover in its moss, into a deep pool among flowers. More than a hundred thousand trees stand on it, near ones to the last leaf and far ones as pictures of themselves under the same sun, and no tree of it is stored. Keys 1 to 9 and 0 go to a view, F flies, X puts you on foot. T turns the hour, G brings fog, H takes the shade of small things away and back, J shortens how far trees cast shade, and K stops building the picture up over frames. The attributes `Seed`, `Radius` (400 to 4000 m), `Wooded` and `PatchSize` make another land, and `View` on the demo's camera the first view. |
| `SurvivalIsles` | Islands to survive on, a new one for every seed: beaches with foam, cliffs and stacks, woods, meadows and creeks, a harbour town, hamlets and lone places joined by roads, with some fifty houses put together from modelled pieces and furnished inside. You come ashore on foot, search houses, eat and drink, find an axe and fell trees, build a fire and carry a lantern by night. Bushes give way, and what you walked down stays down for a while. The panel goes to a dozen places and sets the kind of island, its size, height, woods and towns, the hour, clouds, mist, wind and season while you stand there. `builtin_demos/SurvivalIsles/README.md` has the keys and attributes. |
| `WaterShapes` | Water that needs no lake: a cube of it on posts with crates afloat, a wall through it and a mound of ground reaching into it, a ball painted into the air with a bite taken out, and a pool dug in the ground and painted full. |
| `Oasis` | A small island in the open ocean with a different shore on every side: a flat beach where lines of breakers end in a thin sheet, a steep one of pebbles, a lagoon behind a reef, a cliff with a stack, and low rocks the waves wash over, with a pool, reeds and palms in the middle. The sea finds the ground by itself (`ShoreWaves`). A stone arch by the pool opens on the top of the cliff, and a round mouth on the beach on a place over the sea: palms, bushes, grass and waves are seen through both, and the arch can be walked through. Keys 1 to 9 go to fixed views, F flies the same way round each time, and 0 goes on foot. `demo.attributes=Wormholes=false` leaves the mouths out. Set `WindSpeed`, `WaveDirection` and `Fetch` of `Sea` for another sea. |
| `BlockValley` | A valley of blocks in a block-game texture pack with LabPBR maps, under four looks: plain, a golden evening with sun shafts and bloom, a misty morning, and night with lamps. Leaves, grass and water move in the wind with their shadows. `docs/engine/TEXTURE_PACKS.md` says how to get the packs. |
| `Decals` | Projected decals: bullet holes on a ball, a column, stepped blocks and a swinging board, scorches whose embers die first, footprints, a level puddle over uneven paving, and an area marker that leaves the person in it unpainted. |
| `Effects` | A blast, a firework and a sparking coil, each one `VisualEffect` that plays its parts in time with no script. Around them mesh particles in a quarry yard: stones thrown from a crusher, sparks and swarf off a grinding wheel, a tree of leaves that fall, and paper darts, with their shadows and a mirror. |
| `Fireworks` | A show of three minutes over a night field, set to its own music, and the editor it is made in. 44 kinds of firework go up from wooden racks, and each is a graph of effects: a burst may start another at each of its stars, one into five and on to 625, sparks and smoke lie along the paths of the stars by `TrailOf`, and lamps ride on some of them and light the field. Drag fireworks from the library onto the timeline, onto a rack or onto the grass, and move them to when and where they burst. A datasheet lists number, name and approximate cost of each, a preview flies the picked one, and while the show is paused the stars stand still in the sky. Fly over the field, or press Tab and walk to the racks to load them by hand. Several people can work on one show. K lists the keys. See [the demo's README](../builtin_demos/Fireworks/README.md) and [how it is made](system-plans/fireworks-demo.md). |
| `Fur` | Fur, wool, spikes, long hair and leaves drawn in layers, with no hair cards and no particles: a leopard ball, purple spikes, brown wool, a grey scarf, a fox, a head with long hair, a moustache and stubble, and a hedge in flower. The attribute `View` stands the camera before one of them, such as `demo.attributes=View=Fox`. Studio's Strand Editor makes such coats with sliders; see `docs/engine/SHELLS.md`. |
| `Biomes` | Plants, stones and scales from stacks of biomes, with no instances, cards or particles: a glade under mossy stones with ferns, toadstools and shingled moss, a flower bed whose petals are painted by an image graph, a forest floor with two trunks, a shore of pebbles with an egg in scales, one in spikes, one in feathers, one in crystals and one in cogs whose shape the script codes, and a bank that takes the glade's stack as one of its own small biomes. The attribute `View` is `Glade`, `Bed`, `Forest`, `Shore` or `Bank`. Studio's Biome Editor makes such stacks with sliders and scripts mix them through `ScatterService`; see `docs/engine/SCATTER.md`. |
| `ShaderGallery` | The 35 looks the engine ships for ordinary parts, such as `engine.Burn` and `engine.Grass`, each on a named ball in a hall you walk: name one in `Material.Shader`, then set its values with `SetMaterialParameter`. |
| `PaintedMeadow`, `MixedForest`, `VegetationClimates` | Plants grown from paint: a hill meadow whose grass turns from straw to green to moss with the noise and grows again where you click to paint or erase and gives way to who walks through it, a wood that changes from oak to spruce up a ridge and whose trees you can fell, and one layer with every species on ground that runs from freezing to desert. |
| `ImageComposer` | One picture out of 773 Image Composer nodes in eight chained graphs, every flat node kind used: a lensed black hole, a fractal galaxy, and a ringed planet that turns in three minutes inside an asteroid belt that takes twelve. Click a graph in the list to see its nodes; each client makes it from a seed and the server's time, and `Speed` on `Workspace.ImageComposer` runs the clock faster. |
| `SecurityCameras` | Screens that show what cameras made by a script see, each with its own shader: one at 15 pictures a second, one at two, one a photo taken by `Render()`. |
| `SurfaceMasks` | A hill painted red as "Vegetation" by a script, with a clearing erased at the top and a marker on every place `MaskService` scatters over the paint. |
| `Weather` | A small town in farm country under every weather, on foot. The panel at the side turns the sky from clear through cumulus and fog to rain, gale, dust, snow, blizzard, hail, squall line, supercell and hurricane, or tells one of four stories: a storm that passes, a tornado outbreak, a hurricane with its eye, and a cold front. Sliders set wind, rain, hail, cloud, sight, lightning, dust and the hour. Trees, corn and wires go with the wind, roads get wet and dry again, snow lies on land and roofs, and a gale pushes you along. `Reset scene` puts the country back. The attributes `Look`, `Story` and `Hour` start it, with `_` for a space, such as `demo.attributes=Look=Squall_line,Hour=17`. |
| `Tornado` | The same town with tornadoes from EF0 to EF5 and a monster, one or three at a time, as a cone, a stovepipe, a wedge, a rope, a snake or many whirls. Each forms as a real one does: the cloud sinks and turns, dust whirls on the ground, a tip comes down between them, and at the end it gets thin, snakes and lifts off. One `WeatherVortex` each makes the wind that everything goes by: the funnel, the dust, the rubbish, roofs that peel, power lines that snap, houses that leave the ground whole, trees pulled out by the roots, and you. The panel steers them, and `Reset scene` builds the town again. The attributes `Size`, `Shape`, `Hour`, `Life`, how far it grows from 0 to 1, and `At`, how near it starts in metres, start it, such as `demo.attributes=Size=EF5,At=200`. |
| `RenderGraphStation` | One subgraph shared by two effects: a tight halo and a wide, hue-turned one round five lamps, both `station.halo` with other parameters. They stand at the start of the frame's `post` layer and need no wires. Run it with `--render-pipeline` and `RenderGraphStation.pipeline`, which is a set. |
| `RecursionHall` | A hall that never ends, whichever way you look: two mirrors face each other, the doorways in the side walls are two mouths of one wormhole, and a monitor films itself. The frame states how deep, how sharp and how dear the inner views are, and names a cheaper frame for the monitor. Run it with `--render-pipeline` and `RecursionHall.pipeline`, which is a set. |
| `ViewModes` | One harbour town seen in 3D, orthographic, pseudo 3D and 2D by one camera. Keys 1 to 4 choose, and until then it changes every six seconds. Add `--render-pipeline "Default 2D"` to see the frame made for flat games. |
| `Space Demo` | A film of 78 seconds that plays itself and loops: an astronaut comes to a wrecked ring station over a planet, in 14 shots with hard cuts between far apart sets. One clock moves cameras, astronaut and machines, so any frame can be made again, and each shot has its own light, lens and grade. All of it is raster; the attribute `Traced` draws the near shots with a traced profile to compare. Right and left step through the shots, space stops the clock, L repeats a shot. It starts once what its first shot shows is built. It builds the rest while it plays, in the order of the shots, and a cut waits only for what its own shot shows. Every player has a film of their own, made and played on their side alone: the server sends the scripts for it and nothing else, and has nothing to show in Studio's Run. |
| `BlackHoleSimulator` | A black hole in a disk of burning gas, as it would really look: a `GravitationalLens` marches each ray along its bent way, so the disk behind the hole is seen over and under it, and light that went round it makes a thin ring. Beside it turn a ring ship and a small dark planet, and the sun of another sky lights them through a wormhole. |
| `Cloth`, `ClothBench` | Cloth lattices, strands and garments; one station per cloth behaviour, each printing `PASS` or `FAIL` for the promise it checks (the `[slow]` case `ClothBench stations pass` fails on any `FAIL`). Its weight ladder drops balls of 0.5 to 16 kg one after another on a trampoline, shows the sheet's stretch as a share of its tear limit over the frame and prints a verdict a ball, the heaviest tearing through; the deform case `a trampoline takes heavier balls until one tears through` is its gate, and the e2e case leaves it out. V steps the ClothBench client through its stations' views. |
| `Water` | One valley in the rain: a lake with waves, a boat and crates on it, a river that falls into it, and a pool behind a dam that is pulled out every 40 seconds to flood the meadow below. |
| `WaterRipples` | What the wind does to small ripples: four basins side by side under a low sun, one still, one in a breeze, one in a gale, and one with a current and no wind. |
| `Tuft` | A film nobody plays: a small furry creature runs, climbs, glides and swims through a village, a wood, a valley, a coast, the sea floor and a cave, in nineteen shots with hard cuts that then begin again. Everything in it is made by its scripts, and one clock moves all of it, so any moment can be shown again. Each player has a film of their own, made on their side when they join; the server sends none of it. |
| `Concert` | A band on a stage with a tank plays its own song to 5,200 people, as a film with cuts. A song sheet beside the sound has its tempo, parts, drums and words, and flames, sparks, rockets, moving lamps, wall, band, crowd and cameras follow that sheet alone. A tool writes the sheet of any sound file, so your own song gets a show of its own. The crowd is one instance group a body, moved by its vertex shader. Left and right step through the song, space holds, C changes the camera. See [how to bring a song](../builtin_demos/Concert/README.md). |
| `Reef` | A dive over a coral reef that plays itself, in eight shots: down through the waves, over a garden of corals, up to an anemone and its clownfish, sharks in a lane of sand, an arch hung with sea fans, a turtle, a ball of jacks over the deep and a manta against the sun. Corals, fish and beasts are geometry made by scripts, whole schools swim in a vertex shader, and every picture on them is an Image Composer graph. One clock moves all of it. Right and left step through the shots, space holds, L repeats one. |
| `MotionMatching` | A runner told only where to go: a motion matcher picks every step, planted feet are held, a ponytail swings, and a large head beside him says a line with morph targets. The walking is made in code, not captured. |
| `SoftBodies`, `SkinBench`, `RainYard` | Soft bodies and spring bones; skin deformation; water on surfaces. |
| `WormholeLab`, `WormholeDoors`, `WormholeBalls`, `WormholeBreath`, `WormholeFlythrough` | Wormholes in one world: the lens, flat doorways, physics through every mouth shape, a throat that changes size, a long throat. |
| `WormholeLight` | A white gallery with no lamp, lit only by what comes through its doorways: a red room on the left, a blue one on the right, each hundreds of metres away. When the red lamp goes out, blue light crosses the gallery and fills the red room. A glowing block takes its own light from room to room, and the doorway in the back leads to the one in front. `demo.attributes=Traced=false` draws it without rays. |
| `WormholeHub`, `WormholeLoop`, `WormholeWorlds`, `WormholeLightWorlds`, `CrossWorldSeam`, `ImmersivePortals` | Wormholes between worlds, on one client or on several servers. Studio's Demos menu makes every world of the one you pick, and Play in one runs the others with it. A flat doorway shows the world behind it, with the doorways in that world showing theirs. A bent mouth between servers is black until they run with `--presentation-program` and the client's path. |
| `Teleport` | `TeleportService` between servers: alone, as a party, to a private server, and asked for by a client. Run `scripts/demos/run-teleport.sh`. |
| `StreamedTown` | A town two kilometres across of which each client is sent only the cells near it, with pads that load the far end before they send a player there, a dungeon under the street that only those who go down are sent, a vault in it opened for one player, and a mill kept running for everybody. Run it with `SCENE=StreamedTown.luau scripts/demos/run-local-server.sh 1`. |
| `NonEuclidean`, `Hallway`, `Portals-1-world` | Spaces that are larger or smaller inside than outside. |
| `Tunnels` | Two tunnels to walk through: one of thirty-two metres that takes four to cross, and a box of four metres that takes twenty-eight. A garden grows round them, neon rings light the inside, and that light is traced through the doorways. `demo.attributes=View=Film` plays the walk through both. |
| `Mirrors-1-world` | A hall of mirrors with a lens of its own on each wall: night vision, heat, a security camera, a swirl. Neon lamps, glass and a train of lit blocks go through two free gates, and the mirrors show all of it, gates too. |
| `Mirrors-4-worlds`, `StressMirrors` | Views between worlds, a mirror ball. |
| `InterfaceEffects` | A reward screen whose motion is `ParticleEmitter2D`s: twinkles along a card's rounded border, confetti, a burning fuse, abilities that charge, clipped snow, ink that multiplies, a coin with a trail, and embers on a banner in the world. |
| `Interface`, `UiLab`, `NodeGraph` | A game HUD, the interface test scene, node graphs drawn from a script. |
| `Localization` | A shop in five languages, switched while it runs. |
| `Autoplay` | A small game that a script plays with `AutomationService`: it presses Start, picks up four coins over hurdles and claims the prize, with the mouse and the keyboard only. F11 takes the input back. |
| `VirtualHands` | Two hands from another program, 21 points each, and a lamp that a pinch lights. Run it with `--device-bridge 8740`, and feed it with `python3 scripts/devices/hand_tracker.py --synthetic 60`. |
| `InputActions` | A crane yard: walking and driving are two contexts of one action map, the panel shows what each action is bound to on the device used last, and two buttons rebind an action and turn holding into pressing. |
| `Orrery` | Ten spells, each a film of ten to seventeen seconds. A white-haired elf in a dark blue robe stands on a summit above the clouds, before a great orrery. Keys 1 to 9 and 0 cast: a comet, a pillar of sea water, a kiln, a wood of glass, a storm, a small world made of rubble, a black hole that bends the light, a dome of northern light, a choir of moths, and a sun that ends the night. An aimed spell goes to the ring on the floor, which follows the mouse, and Space ends a film. The hair, robe and staff move by script, and the models, pictures and sounds come from scripts in its `source` folder. `demo.attributes=Spell=7` starts with a spell. |
| `IceThrone` | A dark palace of ice to walk through: a long hall with armoured horsemen round a medallion, opened runic doors, and a throne room under a vault hung with crystals, where a queen of ice rises and casts. The player is a visitor in a hooded cloak. Its models were made in Blender and lie in its folder. Mist, moon shafts and the grading are two render passes of its own. |
| `StressParticles` | Every property of `ParticleEmitter` in a bay of its own, then a field of thousands of them, with two gates that show it from its far corner and from inside a ring of fire. `demo.attributes=Stage=false` leaves the bare grid, to measure it. |
| `CrowdStress`, `ScatterStress`, `JointChainStress`, `ReplicationStress`, `StressPhysics`, `StressScripts`, `StressChurn` | Load scenes, one per system. |

## Demo GIFs

### Blackhole Lens Effect
<img src="../assets/demos/blackhole-lens-effect-demo.gif" width="1000px">

### Block Cyclone
<img src="../assets/demos/block-cyclone-demo.gif" width="1000px">

### Finite Repeating Mirrors
<img src="../assets/demos/finite-repeating-mirrors.gif" width="1000px">

### Magic Framegraph
<img src="../assets/demos/magic-framegraph-demo.gif" width="1000px">

### Magic Heap
<img src="../assets/demos/magic-heap-demo.gif" width="1000px">

### Material Ball LOD
<img src="../assets/demos/material-ball-lod-demo.gif" width="1000px">

### Mirror Shaders
<img src="../assets/demos/mirror-shaders-demo.gif" width="1000px">

### Non-Euclidean Tunnels
<img src="../assets/demos/non-euclidean-tunnels-demo.gif" width="1000px">

### Oasis Wormholes
<img src="../assets/demos/oasis-wormhole-demo.gif" width="1000px">

### Particle Flipbook
<img src="../assets/demos/particle-flipbook-demo.gif" width="1000px">

### Particles Stress
<img src="../assets/demos/particles-stress-demo.gif" width="1000px">

### Portal Lights
<img src="../assets/demos/portal-lights.gif" width="1000px">

### Tornado
<img src="../assets/demos/tornado-demo.gif" width="1000px">

### Weather
<img src="../assets/demos/weather-demo.gif" width="1000px">

