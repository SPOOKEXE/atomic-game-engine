#pragma once

// From what an author wrote to GLSL the compiler takes.
//
// A `ShaderScript` is either a whole fragment program (it holds `main`) or a
// surface: `void Surface(SurfaceInput i, inout SurfaceOutput o)`, and optionally
// `vec3 Light(SurfaceOutput s, LightSample l)`. A surface is wrapped with the
// engine's declarations, lighting loop and outputs, once per pass it is drawn
// in. A script may instead define `vec4 Content(ContentInput i)`, a hook that is
// compiled into the particle, GPU particle field and cloud programs (see
// `content-hook.glsl` and `ContentProgram`). All kinds may `#include` a
// `ShaderModule` of the world by name, or an engine module:
//
//   engine/surface   SurfaceInput, SurfaceOutput, LightSample, DefaultSurface
//                    (always present in a surface)
//   engine/pass      PassInput and the images a `vec4 Pass(PassInput i)` or a
//                    `void Compute(PassInput i, ivec2 pixel)` reads, and
//                    `Store` for the latter, with `CameraRay` and `CameraPosition` of
//                    the picture it is drawn over (always present in a pass)
//   engine/brdf      lobes for a Light function (always present in a surface)
//   engine/vertex    VertexInput for an optional `void Vertex(inout VertexInput v)`,
//                    which runs after skinning in world space in every pass the
//                    surface draws through, shadows and the motion image included
//   engine/look      noise, tiles, shells and sprites in the part's own space, for
//                    a script whose Vertex calls `PassObjectSpace`
//   engine/ground    GroundMaterial: ground of up to four materials at a point, read from two
//                    texture arrays, three sided and without visible repeats
//   engine/rain      RainExposure, RainRate, RainDirection and Lagarde's ripples
//   engine/wet       ApplyWetness, standing water and the part's `SurfaceWetness`
//                    state (brings engine/rain)
//   engine/raindrops ApplyRainDrops, drops drawn as lenses (brings engine/wet)
//
// The rain three are included only when asked, since each declares a sampler.
//   engine/wrinkle   folds shaded from a Tension channel (`WrinkleHeight`,
//                    `WrinkleNormal`, `TensionAxis`, `TensionDebugColour`)
//
// Whatever way the engine stores depth, a script's `gl_FragCoord.z` and `gl_FragDepth` are
// 0 at the near plane and 1 at the far one.
//
// Text in, text out: nothing here touches a device or a store.
//
// @tier L12 · client

#include <engine/scene/materials/MaterialLayout.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace engine::render {
	// Largest assembled author text, include depth and module count.
	inline constexpr size_t MAX_SHADER_AUTHOR_BYTES = 1024 * 1024;
	inline constexpr size_t MAX_SHADER_INCLUDE_DEPTH = 16;
	inline constexpr size_t MAX_SHADER_INCLUDES = 64;

	// The text of a world's module, or nothing when the world holds none.
	using ShaderModuleResolver = std::function<std::optional<std::string>(std::string_view name)>;

	// The engine programs a `Content` hook is compiled into, in
	// `ShaderAssembly::ContentPrograms` order.
	enum class ContentProgram : uint8_t {
		Particle,
		ParticleField,
		Clouds,
		WeatherClouds,
		// The transparent layer's particle program.
		ParticleLayer,
		// The weather fallback, drawn when the weather volume cannot be integrated.
		WeatherFallback,
	};
	inline constexpr size_t CONTENT_PROGRAM_COUNT = 6;

	// Whether a content program is a compute stage.
	constexpr bool IsContentCompute(size_t program) {
		return program == size_t(ContentProgram::Clouds) || program == size_t(ContentProgram::WeatherClouds);
	}

	// The engine vertex stages a surface's `Vertex` hook is placed in.
	// `Fin` stands the edges of a shelled surface up at its silhouette. `Velocity` draws
	// where a surface is and was, for the motion image.
	enum class VertexStage : uint8_t {
		Opaque,
		PackedOpaque,
		Shadow,
		PackedShadow,
		Fin,
		PackedFin,
		Velocity,
		PackedVelocity,
	};
	inline constexpr size_t VERTEX_STAGE_COUNT = 8;

	// What assembly produced.
	struct ShaderAssembly {
		// GLSL for the forward pass, or the whole program.
		std::string Forward;
		// GLSL for the G-buffer pass; empty for a whole program.
		std::string GBuffer;
		// GLSL writing the surface into five UV-space targets, for baking a
		// layer prefix; empty for a whole program.
		std::string Bake;
		// Whether the source declared a Surface.
		bool Surface = false;
		// Whether it declared a Pass, which is drawn over the lit image.
		bool Pass = false;
		// A surface's `void Vertex(inout VertexInput v)` inside each engine vertex
		// stage it draws through, in `VertexStage` order; empty without one. The motion
		// stages are empty as well for one that leaves `Position` alone, the shadow stages
		// for one that leaves `UV` alone too, and the fin stages for one without shells.
		std::array<std::string, VERTEX_STAGE_COUNT> Vertex;
		// Whether the pass is `void Compute(PassInput i, ivec2 pixel)`, compiled
		// for the compute stage.
		bool Compute = false;
		// Whether the source declared a `Content` hook rather than a program.
		bool Content = false;
		// A `Content` hook inside each engine program, in `ContentProgram` order;
		// `IsContentCompute` says which are compute stages. `Forward` holds the first.
		std::array<std::string, CONTENT_PROGRAM_COUNT> ContentPrograms;
		// Whether what it draws may change with the clock alone. A guess from its words,
		// which may be wrong only by saying yes.
		bool Timed = true;
		// Whether it declared a Light as well.
		bool Lit = false;
		// How it is drawn in layers, from `#pragma shells`.
		scene::SurfaceShells Shells;
		// The named images a pass reads, in binding order.
		std::vector<std::string> Images;
		// Why there is no text; empty on success.
		std::string Error;
	};

	// Expands and wraps one script. Compile errors name the author's own file and
	// line, including those inside modules.
	ShaderAssembly
	AssembleShader(std::string_view name, std::string_view source, const ShaderModuleResolver &modules);

	// The text of an engine module, or nothing.
	std::optional<std::string_view> EngineShaderModule(std::string_view name);

	// Whether every surface already holds an engine module, so including it adds nothing.
	bool AlwaysPresentEngineModule(std::string_view name);

	// The engine module another one needs included before it, or nothing.
	std::optional<std::string_view> EngineModuleNeeds(std::string_view name);
}
