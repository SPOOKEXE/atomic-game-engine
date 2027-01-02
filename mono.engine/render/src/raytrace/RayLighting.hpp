#pragma once

// Real-time light by rays (R08): what the `ray-trace` and `path-trace` nodes
// record. Both start at the surfaces the rasteriser drew and follow the same
// paths as the reference picture, through `path-common.glsl`.
//
// `ray-trace` answers up to three questions for the deferred lighting, each at its
// own size and number of rays: what of the sun is seen, what light comes off the
// surroundings, and what a reflection shows. `path-trace` finds all of a
// surface's light by paths and shades it itself, the sun's from a shadow of its own.
// Glass is over those surfaces, so either sends rays from the eye for it as well and leaves
// a picture of all one sees at it, for the pass that draws glass.
//
// A few rays a pixel are mostly noise, so every answer is averaged with the
// frames before and then blurred along surfaces, the more the less it is sure of:
// Schied et al., "Spatiotemporal Variance-Guided Filtering", HPG 2017. What a
// view remembers for that lives in its `TemporalView`.

#include "RayCache.hpp"
#include "RayScene.hpp"
#include "RendererAccess.hpp"
#include "upscale/TemporalViews.hpp"

#include <SDL3/SDL_gpu.h>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <functional>

namespace engine::render {
	// One question asked with rays.
	struct RayEffect {
		// How many scene pixels a side share a traced one: 1, 2, 4, or 0 for off.
		uint32_t Scale = 0;
		uint32_t Rays = 1;
	};

	// What light off the surroundings is found as.
	enum class RayIndirect : uint8_t {
		// Only how much of it is blocked near by.
		Occlusion = 1,
		// The light itself, colour and all.
		Bounce = 2,
	};

	struct RayLightingSettings {
		// Everything by paths, with `Indirect`'s scale and rays, instead of the
		// three effects.
		bool Paths = false;
		RayEffect Shadows{1, 1}, Indirect{2, 1}, Reflections{2, 1};
		// What is seen at glass and through it, bent.
		RayEffect Refraction{1, 1};
		RayIndirect Gathers = RayIndirect::Bounce;
		// Surfaces light may come off on its way to the eye, counting the one seen.
		uint32_t Bounces = 2;
		// Degrees across the sun. The real one is about half a degree.
		float SunSize = 0.53f;
		// How far away something still occludes, in metres.
		float OcclusionReach = 3.0f;
		// Metres from the camera past which nothing is traced, or 0 for no end.
		float Reach = 0.0f;
		// Metres past which a rough surface's pixel sends its rays every other frame, the
		// sun's shadow apart, or 0 for never.
		float Rests = 100.0f;
		// Nodes of the trees a pixel's bounced light may read before its path ends, or 0 for
		// no end. The card waits for its longest path, so this bounds the time.
		uint32_t Steps = 0;
		// Whether paths may end at light the view keeps by place; see RayCache.hpp.
		bool Caches = true;
		// Rougher surfaces reflect their bounced light instead of a ray's.
		float RoughestReflection = 0.6f;
		// The most light one ray may bring.
		float BrightestRay = 32.0f;
		RayThinning Thinning;
		// Frames averaged, and passes of the blur.
		uint32_t Frames = 32, Passes = 5;
		uint32_t Seed = 0;
	};

	// The parts of a node's work the profiler tells apart.
	enum class RayPart : uint8_t { Trace, Denoise, Resolve, Cache };

	// The images of one frame, all of the scene's size but the sky.
	struct RayLightingFrame {
		SDL_GPUCommandBuffer *Command = nullptr;
		SDL_GPUTexture *Depth = nullptr, *Normal = nullptr, *Material = nullptr, *Albedo = nullptr;
		SDL_GPUTexture *Emissive = nullptr, *Velocity = nullptr;
		// The sky or cloud image, or null for the world's even ambient light.
		SDL_GPUTexture *Environment = nullptr;
		uint32_t Width = 0, Height = 0;
		// Where the sky begins, along the camera's axis.
		float Far = 0.0f;
		// How far the sun's shadow maps show plants around which depth, whose shadow then
		// stands beside the traced one, or 0 for the boxes of haze to stand for them all.
		glm::vec2 PlantsMapped{0.0f};
		// Those maps as the lighting pass reads them, for a path tracer to light by.
		// Null without plants in them.
		SDL_GPUTexture *SunNear = nullptr, *SunFar = nullptr;
		glm::mat4 SunProjection{1.0f};
		float SunTexel = 0.0f;
		// The background's colour, and where a plain fog starts and is whole.
		glm::vec4 Background{0.0f}, Fog{0.0f};
		core::Name Node;
		// Called as each part's passes start.
		std::function<void(RayPart)> Enter;

		// `ray-trace`'s answers: `rgba8`, then two of `rgba16f`.
		SDL_GPUTexture *Visibility = nullptr, *Bounce = nullptr, *Reflections = nullptr;
		// `path-trace`'s picture, `rgba16f`.
		SDL_GPUTexture *Lit = nullptr;
		// What either finds at glass, `rgba16f`, or null for no glass in view.
		SDL_GPUTexture *Glass = nullptr;
		// Whether a flat doorway is in view, for `TemporalView::Doorways` to take what is seen in it.
		bool Doorways = false;
	};

	// What a node keeps for one view. The pairs hold the frame before in the half
	// that `Newest` does not name.
	struct RayLightingImages {
		struct Signal {
			// Once this frame has gone on from the older half of `Light`, the blur's result
			// goes there.
			std::array<TemporalImage, 2> Light, Moments;
			// The averages that tell when the light itself changes, of light off the
			// surroundings alone.
			std::array<TemporalImage, 2> Trends;
			// Which of those the last pass wrote.
			SDL_GPUTexture *Result = nullptr;
		};
		std::array<Signal, 4> Signals;
		// What the signals of one scale share: its surfaces, and images nothing is kept
		// in from one signal to the next.
		struct Size {
			std::array<TemporalImage, 2> Guides;
			// The blur's stopover, one for light and one for shadows.
			std::array<TemporalImage, 2> Work;
		};
		// By scale: full, half and quarter.
		std::array<Size, 3> Sizes;
		// Glass is not among the drawn surfaces, so its rays make a guide of their own.
		std::array<TemporalImage, 2> GlassGuides;
		// What is seen without noise in glass and in the drawn mirrors, which is of one frame
		// alone.
		TemporalImage GlassPlain, MirrorPlain;
		// The scene's depth with the glass in it, for the mouths of wormholes to stay behind.
		TemporalImage GlassDepth;
		// What this frame's rays found of the sun. All other light goes straight to the
		// signal's `Light`.
		TemporalImage Shade;
		// Stand in for outputs a pass has no use for, one for each image the rays write.
		std::array<TemporalImage, 8> Unused;
		SDL_GPUBuffer *Shares = nullptr;
		RayCache Cache;
		uint64_t SkySignature = 0;
		// The view's phase when these were last written.
		uint32_t KeptPhase = 0;
		uint32_t Newest = 0;
		// The scales last traced at, whose change leaves nothing to go on from.
		std::array<uint32_t, 4> Scales{};
	};

	// Traces, denoises and writes one frame's light.
	//
	// @param temporal The view's history, which `velocity` was drawn from.
	// @return False when the device cannot build the passes. A camera or a scene
	//         that cannot be traced is no failure: the outputs say nothing was.
	bool RecordRayLighting(
		RendererAccess::Impl &state,
		const View &view,
		TemporalView &temporal,
		const RayLightingSettings &settings,
		const RayLightingFrame &frame,
		uint32_t &dispatches
	);

	// Bytes of the images a node keeps for one view, without the light it keeps by place.
	uint64_t RayLightingBytes(const RayLightingImages &images);

	void ReleaseRayLighting(SDL_GPUDevice *device, RayLightingImages &images);
}
