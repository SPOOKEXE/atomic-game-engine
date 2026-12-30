# Reef

A dive over a coral reef in eight shots that plays itself and begins again. `Reef.luau` says how to run it, its keys
and the attributes that hold one picture.

| Folder | What is in it |
|---|---|
| `libraries/ReefShow` | the film: one clock, the shots and their cameras |
| `libraries/ReefBed` | the sea floor as a distance to rock, the meshes drawn round it, and where corals are so that fish keep out of them |
| `libraries/ReefCoral` | everything that grows, and where it is planted: 25,000 points of one `InstanceGroup` a kind |
| `libraries/ReefFish` | schools: one mesh each, which a vertex shader lets swim |
| `libraries/ReefBeasts` | sharks, turtle and ray |
| `libraries/ReefWater` | the sea, its light, what drifts in it, sound |
| `../shared/libraries/ReefKit` | builds meshes point by point, makes shaders and materials |
| `../shared/libraries/ReefForms` | the meshes and looks of every coral, fish and big animal; the `Planet` demo has them in its seas too |
| `assets/image` | Image Composer graphs, baked to pictures by the build |
| `source` | what writes the graphs and the sounds |

Where something stands follows from the second of the film alone. So a shot can be held, repeated and recorded:

```
client --script Reef.luau --flag "demo.attributes=Shot=4,Time=6"
```

## Change a picture

Open a graph of `assets/image` in Studio's Image Composer to look at it or to change it by hand. The graphs here are
written by a script, one function for each, and a change by hand is lost when it runs again:

```
python3 builtin_demos/Reef/source/textures.py brain
```

Red and green of every picture are a normal, blue is the height, and alpha says something of its own: the floor
between the ridges of a brain coral, the mouths of polyps, the shape of a sea fan. The shaders give the colour.
`image.phasor` draws the ridges of the brain coral, the ripples of the sand and the ribs of the fan, which it lays round
the foot by the turn and distance that `image.polar` gives it.

All of it was made for this demo.
