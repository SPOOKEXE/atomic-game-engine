# Asset pipelines plan

Build a unified system that takes raw assets and turns them into optimised, deployable engine resources.

Features:
- Pluggable importers for GLTF, FBX, OBJ, PSD, Blender and other formats.
- Automatic mesh optimisation, LOD generation and mesh compression.
- Automatic texture processing, mipmaps, channel packing and platform-specific formats.
- Material conversion and shader compatibility checking.
- Dependency tracking and incremental reimports.
- Asset validation with detailed error reports.
- Deterministic builds and content-addressed caching.
- Automatic asset variants for desktop, mobile and VR.
- Background importing without blocking Studio.
The architecture could look like:
```
Source Assets
     |
     v
Importer Registry
     |
     v
Intermediate Asset Format
     |
     v
Optimisation Pipeline
     |
     v
Platform-Specific Cooker
     |
     v
Content Hash / Build Cache
     |
     v
Asset Manifest
     |
     v
CDN / Game Runtime
```

This would complement the prefab/package system and existing content delivery architecture.

Your roadmap already mentions importing Blender files, but I'd make this a much broader system rather than implementing individual file readers.
