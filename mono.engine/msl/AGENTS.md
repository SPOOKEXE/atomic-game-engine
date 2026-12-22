# msl - module invariants

L11, `client` tier. SPIR-V in, Metal Shading Language out, with the descriptor
indices `SDL_CreateGPUShader` documents.

## Two callers, one translation

`mono.tools/shadercross` translates the built-in shaders during the build, and
`render` translates an authored shader while the engine runs. Keep both on
`Translate`. If they disagreed about which texture is `[[texture(0)]]`, a surface
would sample the wrong map on macOS and nothing would show on Linux.

## Index assignment

- `Translate` gives SPIRV-Cross every index. Its automatic numbering is right only
  for a shader with one resource of each kind.
- The rule is the documentation of `SDL_CreateGPUShader` and
  `SDL_CreateGPUComputePipeline` in SDL, quoted in `Translate.cpp`. Do not change it
  here alone.
- `mono.tools/shadercheck` derives the same rule on its own. Do not make it call this
  module: a checker that links what it checks always agrees.
- `--log msl=trace` prints where each resource landed.

## Links

`core`, for the log only. Add no other first-party dependency, since a build tool
links this. No SPIRV-Cross type appears in a public header.

## What is verified

`just shader-check` checks structure, entry point and binding indices. Nothing here
has run on a Metal device: say so in a report. `docs/DEFERRED.md` D00001 holds what
is left.

The suite needs a complete compiled module. `tests/fixtures/Fragment.hpp` is one, and
`tests/Translate.cpp` carries its GLSL and the command that rebuilds it. Keep them in
step.
