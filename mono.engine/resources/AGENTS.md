# resources - module invariants

L11, `client` tier. The engine's built-in GLSL in `shaders/`, and the one function
that names where the build stages it.

## What belongs here

- A default shader that something consumes. A selectable `.frag` also goes in
  `render::BuiltInShaderNames`, or it compiles, stages and is loaded by nothing.
- A `.glsl` here that an authored surface can include (`engine-look.glsl`,
  `engine-wet.glsl`) also goes in `ShaderAssembly.cpp`'s `ENGINE_MODULES`. The
  surfaces the engine ships as source are in `scene/shaders/`, not here.
- No device, SDL or pipeline. `render` decides what a shader is bound to.
- No mesh or texture file that code can generate. `assets::MakeBuiltin` and
  `render::MissingTexture` own those, and a checked-in copy would drift.
- No shader a game author wrote. `render::ShaderCompiler` handles those at run time.

A program that wants these files links this module, and never reaches into another
module's `shaders/`. It stays `client`, because a module with shaders needs `glslc`,
which a server-only configure does not have.

## Values read from C++ at configure time

`CMakeLists.txt` reads `MAX_SCENE_LIGHTS` (`render/SceneLight.hpp`),
`MAX_SCENE_VOLUMES` (`scene/environment/Sunlight.hpp`) and `GPU_INSTANCE_WORDS`
(`render/src/presentation/InstancePacking.hpp`), and passes them as defines. A shader
never carries its own literal.

- They are file reads upward, never link edges.
- If a declaration moves or changes shape, change its regex in the same commit. The
  configure fails until you do.
- A define reaches every shader here, so give it a name no shader uses.

## Two forms of every shader

The build stages `.spv` and `.msl`. The device decides which one is opened, so
`Shader` takes a `ShaderForm` and has no default. `just shader-check` checks both. It
checks structure and binding indices, not that MSL runs.
