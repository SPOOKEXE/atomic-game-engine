#pragma once

// The ray tracing settings of the Lighting service: what a game asks of the rays that light
// its world, one option each. They name no graph node, so a server holds them like any other
// setting, and `render::RaytraceDocument` turns them into a frame.
//
// @tier L7 · shared

#include <engine/ecs/ClassId.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/ecs/StoreFwd.hpp>

#include <cstdint>
#include <optional>

namespace engine::scene {
	// What rays light: the parts the options name with the rasteriser doing the rest, or
	// everything by following paths.
	enum class RaytraceMode : uint8_t { Hybrid, PathTraced };

	// How many of a picture's pixels send rays, along each side. The rest go by the rays
	// around them, so less is faster and softer.
	enum class RaytraceResolution : uint8_t { Off, Quarter, Half, Full };

	// What builds the picture up from the pixels drawn. `None` draws every pixel of the view.
	enum class RaytraceUpscaler : uint8_t { None, Temporal, FSR1, FSR2 };

	// Ready choices of all the settings, cheapest first. The three with a name in common with
	// one of the engine's traced frames light the world as it does, for every pixel of the view
	// and with no upscaler. `Balanced` has the mirrors and glass of `Quality` and nearly the
	// indirect light of `Performance`.
	//
	// @since v0.28
	enum class RaytraceProfile : uint8_t { Off, Performance, Balanced, Quality, PathTraced, Custom };

	// The `Raytrace` properties of `Lighting`, in a component the first write adds. The defaults
	// are the `Quality` profile, switched off.
	//
	// They were an instance of their own once, a child of `Lighting`. That class still works;
	// see `RaytraceOptionsHolder`.
	//
	// @since v0.28
	struct RaytraceOptions {
		// Metres within which something nearby darkens a surface, with `OcclusionOnly`.
		float OcclusionDistance = 3.0f;
		// Rougher surfaces show their bounced light in place of a reflection.
		float ReflectionRoughness = 0.6f;
		// Degrees across the sun, which decide how soft its shadows are.
		float SunSize = 0.53f;
		// Metres from the camera past which nothing is traced, or 0 for no end.
		float MaxDistance = 0.0f;
		// Metres past which a rough surface sends its rays every other frame, or 0 for never.
		float RestDistance = 100.0f;
		// How finely rays see far things: 2 keeps shapes and materials to twice as far.
		float Detail = 1.0f;
		// The most light one ray may bring, which bounds bright specks.
		float BrightestRay = 32.0f;
		// The part of each side of the view that is drawn before `Upscaler` builds it up.
		// Without an upscaler all of it is.
		float ResolutionScale = 0.75f;
		// How much the upscaled picture is sharpened.
		float Sharpness = 0.2f;

		// Rays a traced pixel sends for each part of the light.
		//@{
		int32_t ShadowRays = 1;
		int32_t IndirectRays = 1;
		int32_t ReflectionRays = 1;
		int32_t RefractionRays = 1;
		//@}
		// How many more surfaces light may come off after the first.
		int32_t Bounces = 4;
		// Tree nodes a bounced path may read before it ends, or 0 for no end.
		int32_t BounceSteps = 0;
		// The most triangles the rays' copy of the world holds.
		int32_t MaxTriangles = 1'048'576;
		// Frames a pixel averages.
		int32_t HistoryFrames = 32;
		// Times a pixel is blended with those around it on the same surface.
		int32_t DenoisePasses = 5;

		RaytraceMode Mode = RaytraceMode::Hybrid;
		RaytraceUpscaler Upscaler = RaytraceUpscaler::None;
		// The size each part of the light is traced at. `Off` leaves it to the rasteriser.
		// `PathTraced` has one size for all but glass, `GlobalIllumination`'s, and no `Off`.
		//@{
		RaytraceResolution Shadows = RaytraceResolution::Full;
		RaytraceResolution GlobalIllumination = RaytraceResolution::Half;
		RaytraceResolution Reflections = RaytraceResolution::Full;
		RaytraceResolution Refraction = RaytraceResolution::Full;
		//@}
		// Whether the indirect light is only how open a surface is to the sky.
		bool OcclusionOnly = false;
		// Whether paths may end at light kept by place, which is faster and settles sooner.
		bool LightCache = true;
		// Whether rays light this world. Off, `Lighting.RenderingProfile` says how.
		bool Enabled = false;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};

		bool operator==(const RaytraceOptions &) const = default;
	};

	// Options with every number in the range its property documents.
	RaytraceOptions ClampedRaytraceOptions(RaytraceOptions options);

	// Which profile the options are. Nothing remembers the one that was chosen, so any setting
	// that differs makes it `Custom`.
	//
	// @since v0.28
	RaytraceProfile RaytraceProfileOf(const RaytraceOptions &options);

	// The options after somebody chose a profile. `Off` and `Custom` only switch the rays, and
	// every other one sets all there is.
	//
	// @since v0.28
	RaytraceOptions WithRaytraceProfile(RaytraceOptions options, RaytraceProfile profile);

	// The instance whose `RaytraceOptions` are those of a Lighting service: the first
	// `RaytraceOptions` instance under it, which old games and scripts have, or else the service
	// itself, which may hold none yet. The service's properties read and write that one, so the
	// two never disagree.
	//
	// @since v0.28
	ecs::Entity RaytraceOptionsHolder(const ecs::Store &store, ecs::Entity lighting);

	// The options this machine draws a world with, clamped, or nothing when they are off or
	// missing. Nothing either on a joined machine that picked a `Lighting.RenderingProfile` for
	// itself, since a player's choice goes first.
	//
	// @param store The world.
	// @since v0.28
	std::optional<RaytraceOptions> RaytraceOptionsOf(const ecs::Store &store);

	// Registered with the scene's own components and classes.
	//@{
	void RegisterRaytraceOptionsComponent();
	void RegisterRaytraceOptionsClass(ecs::ClassId instance);
	void RegisterRaytraceLightingProperties(ecs::ClassId lighting);
	//@}
}
