# Data generation


use game engine to generate anime-like scenes
black-white with outline like manga panels
2d and 3d and cross skeletons
Qwen-Image-Layered slices as well
segmentation, bboxes, boundary (detection/polygon/segmentation)
different noises and levels of noise (and predict it separately) with clean images too with no noise
occulusion, polygon mesh, skeleton
spatial relationships (coarse labels like "left of", "ne", "north east", "inside", "above"
radians labels like 45 radians and 28.6 radians relative upwards, and degrees like 48 degrees relative up, 47* (actual unicode though) relative up) as spatial relationship
flat color, depth, shadows, normals, shaders,
Live2D/3D. idea is: realism + cartoon + anime + monochrome + auto-generate different color palettes -> works on any images -> extract all features seamlessly really fast in a model.
camera location, orientation and fov (camera is rotating left...)
spin image / objects around and guess the angles/vector3 of rotations (natural + formatted json + numerical heads)
guess object local orientation from perspective of camera (turning slightly left and kneeling down in respect to the camera)

`Atomic-Game-Engine/data-features/` folder.

Also vr-models can be used for characters to test it out, but future-wise I want the character creator (plugin) to be finished with different base meshes, clothes, customisations, etc.

```
I would make data-features/ the foundation of a larger system with four distinct responsibilities:
1. DataFactory: Generates scenes, characters, objects, materials, animations and variations.
2. FeatureFactory: Extracts exact geometric, visual, spatial and temporal ground truth.
3. TransformationFactory: Changes scenes through descriptions, shaders, materials, palettes, animation and camera operations.
4. DatasetFactory: Selects, balances, versions and exports training datasets.
```

Keep your existing MCP support as the orchestration interface. That means an agent can eventually request something like:

"Generate 500 diverse anime characters, each with three outfits, four poses, five lighting conditions and clean/noisy image pairs. Export segmentation, depth, normals, skeletons and spatial annotations."

And the engine executes it reproducibly.

The most important architectural decision: don't make this just an image generator. Make it a generator of controllable visual worlds with complete ground truth. That gives you a much broader training-data source for the eventual model.
