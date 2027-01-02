#pragma once

// GLSL the runtime compiler needs as text, written by mono.build/EmbedShaders.cmake
// from the same files the build compiles. Includes are already expanded.

#include <string_view>

namespace engine::render {
	extern const std::string_view SURFACE_SHADING_GLSL;
	extern const std::string_view ENGINE_BRDF_GLSL;
	extern const std::string_view ENGINE_SURFACE_GLSL;
	extern const std::string_view ENGINE_SURFACE_MAIN_GLSL;
	extern const std::string_view ENGINE_PASS_GLSL;
	extern const std::string_view ENGINE_RAIN_GLSL;
	extern const std::string_view ENGINE_WET_GLSL;
	extern const std::string_view ENGINE_RAINDROPS_GLSL;
	extern const std::string_view ENGINE_VERTEX_GLSL;
	extern const std::string_view ENGINE_WRINKLE_GLSL;
	extern const std::string_view ENGINE_LOOK_GLSL;
	extern const std::string_view ENGINE_GROUND_GLSL;
	extern const std::string_view ENGINE_SCATTER_GLSL;
	extern const std::string_view ENGINE_SHELL_GLSL;
	// What each image graph node kind does, for the shaders that draw several nodes.
	extern const std::string_view IMAGEGRAPH_KINDS_GLSL;
	// The engine's vertex stages, for a surface's `Vertex` hook.
	extern const std::string_view OPAQUE_VERTEX_GLSL;
	extern const std::string_view PACKED_OPAQUE_VERTEX_GLSL;
	extern const std::string_view SHADOW_VERTEX_GLSL;
	extern const std::string_view PACKED_SHADOW_VERTEX_GLSL;
	extern const std::string_view VELOCITY_VERTEX_GLSL;
	extern const std::string_view PACKED_VELOCITY_VERTEX_GLSL;
	// The programs a `Content` hook is compiled into, in `ContentProgram` order.
	extern const std::string_view PARTICLE_FRAG;
	extern const std::string_view GPU_PARTICLE_FIELD_FRAG;
	extern const std::string_view ENVIRONMENT_CLOUDS_COMP;
	extern const std::string_view WEATHER_RECONSTRUCT_COMP;
	extern const std::string_view PARTICLE_LAYER_FRAG;
	extern const std::string_view WEATHER_FALLBACK_FRAG;
}
