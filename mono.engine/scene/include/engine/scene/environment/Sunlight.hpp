#pragma once

// The world's resolved lighting, and where it comes from.
//
// Here rather than in `render` because simulation-side code (portal image
// requests, presentation) asks for the sun too.
//
// `Lighting` is the authored source. `LightingOf` resolves its clock and
// latitude into one directional light, then resolves effect children and ambient
// terms without making the renderer search an instance tree. A legacy `Sun` resource
// remains an explicit C++ override for the direction and ambient term.
//
// @tier L7 · shared

#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/scene/Volume.hpp>
#include <engine/scene/content/RenderFeatures.hpp>
#include <engine/scene/content/RenderPasses.hpp>
#include <engine/scene/content/ShaderLens.hpp>
#include <engine/scene/environment/Atmosphere.hpp>
#include <engine/scene/environment/BouncedLight.hpp>
#include <engine/scene/environment/LightingEffects.hpp>
#include <engine/scene/environment/PlayerGraphics.hpp>
#include <engine/scene/environment/ReflectionProbe.hpp>
#include <engine/scene/environment/SunShadows.hpp>
#include <engine/scene/portals/Wormhole.hpp>

#include <array>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// A pixel samples every active entry, so the cap is renderer work rather
	// than an arbitrary hierarchy restriction. Additional authored volumes stay
	// valid scene data and are simply not selected for this presentation frame.
	// Sixteen retains TornadoSim's ten local funnel, rain and anvil cells while
	// leaving a bounded worst case for the fragment march.
	inline constexpr size_t MAX_SCENE_VOLUMES = 16;

	// Where the sun shines *towards*, as a unit vector.
	//
	// **Towards and not from**, matching `opaque.frag`, which negates it to get
	// the direction to the light. Down and across, so a box has a lit face, a
	// shaded face and a shadow with a length to it - a light straight overhead
	// gives every upright surface the same tone and reads as no lighting at all.
	inline constexpr core::Vector3 SUN_DIRECTION{-0.45f, -0.8f, -0.4f};

	// What reaches a surface the sun does not.
	//
	// **Blue, and not grey.** Ambient stands in for the sky here, and a sky is
	// blue; a neutral ambient makes a shadowed face read as a darker copy of a
	// lit one rather than as a face in shade.
	inline constexpr core::Color3 SUN_AMBIENT{0.26f, 0.28f, 0.34f};

	// The world's directional light.
	//
	// @since v0.15
	struct Sun {
		// Which way it shines, as a unit vector. Normalised on read rather than
		// on write, so a world may set an unnormalised one and mean it.
		core::Vector3 Direction = SUN_DIRECTION;

		// What reaches a surface it does not.
		core::Color3 Ambient = SUN_AMBIENT;
	};

	// Everything a world contributes to its built-in lighting model.
	//
	// Values are resolved from the `Lighting` service once per presented world.
	// The renderer receives this copy, so no pointer crosses the world boundary
	// and recursive portal views can reuse the same authored state with their
	// own eye position.
	//
	// @since v0.16
	struct WorldLighting {
		// Which way the sun shines towards, as a unit vector.
		core::Vector3 Direction = SUN_DIRECTION;

		// Light present on every face.
		core::Color3 Ambient = SUN_AMBIENT;

		// Sky light applied according to how far a face points upward.
		core::Color3 OutdoorAmbient{};

		// The directional contribution after `Brightness` and daylight are
		// applied.
		core::Color3 Direct{1.0f, 1.0f, 1.0f};

		// What distant geometry fades towards.
		core::Color3 FogColor{};

		// The authored world feature layer copied from the Lighting service.
		RenderFeaturePolicy RenderFeatures;

		// Whether ambient occlusion traces at half resolution and upsamples by
		// depth, from `Lighting.AmbientOcclusionQuality`.
		bool HalfResolutionAmbientOcclusion = false;

		// Screen-space reflections, from `Lighting.ScreenSpaceReflections`.
		ScreenSpaceReflectionsQuality ScreenSpaceReflections = ScreenSpaceReflectionsQuality::Off;

		// Light off the surfaces in the picture, from `Lighting.BouncedLight`.
		BouncedLightQuality BouncedLight = BouncedLightQuality::Off;

		// The baked boxes, in the order `ResolveLightProbes` gives them.
		std::array<LightProbeState, MAX_SCENE_LIGHT_PROBES> LightProbes{};
		size_t LightProbeCount = 0;

		// The baked surroundings, in the order `ResolveReflectionProbes` gives them.
		std::array<ReflectionProbeState, MAX_SCENE_REFLECTION_PROBES> ReflectionProbes{};
		size_t ReflectionProbeCount = 0;

		// How far and how finely the sun's shade is drawn.
		SunShadowSettings SunShadows;

		// How much of what the world asks for the player wants drawn, from `PlayerGraphics`.
		QualityLevel Quality = QualityLevel::Game;

		// Passes a script added over the lit image, in order.
		std::array<ResolvedPass, MAX_RENDER_PASSES> Passes{};
		size_t PassCount = 0;

		// Where the distance fade starts and becomes complete, in metres. The
		// far default range keeps a world without FogEffect clear in normal views.
		//@{
		float FogStart = 1000000000.0f;
		float FogEnd = 1000001024.0f;
		//@}

		// Above zero, metres of haze that take the place of `FogEnd`: past `FogStart` its share
		// is 1 - exp(-metres / HazeDistance), so it is never complete.
		float HazeDistance = 0.0f;

		// The bloom controls resolved from a BloomEffect. The renderer filters HDR
		// radiance before it applies the display transform.
		//@{
		float BloomThreshold = 1.0f;
		float BloomIntensity = 0.0f;
		float BloomRadius = 6.0f;
		//@}

		// The depth-of-field and god-ray controls resolved from effect children. They stay
		// with the resolved world lighting so portals and ordinary views agree.
		//@{
		float DepthOfFieldIntensity = 0.0f;
		float DepthOfFieldFocusDistance = 24.0f;
		float DepthOfFieldFocusRange = 8.0f;
		float DepthOfFieldRadius = 6.0f;
		float GodRayIntensity = 0.0f;
		float GodRayThreshold = 1.0f;
		float GodRayRadius = 48.0f;
		//@}

		// The first StarsEffect beneath `Lighting`, with its values clamped.
		// Enabled is false when the world has none or the first one is disabled,
		// and then the sky pass draws no stars.
		StarsEffect Stars{.Enabled = false};

		// The first AuroraEffect beneath `Lighting`, by the same rules.
		AuroraEffect Aurora{.Enabled = false};

		// The first skybox, atmosphere and cloud providers beneath `Lighting`.
		// This is one resolved value rather than parallel renderer state, so a
		// redraw signature and a render pass cannot select different siblings.
		//
		// @since v0.19
		Environment EnvironmentState;

		// The bounded participating-media snapshot. The values were resolved from
		// placed `Volume` instances while the world was entered and are safe to
		// retain across the renderer boundary.
		std::array<VolumeState, MAX_SCENE_VOLUMES> Volumes{};
		// Number of leading entries in Volumes selected for this presentation frame.
		size_t VolumeCount = 0;

		// World-space screen effects selected while the world is entered. As with
		// volumes, this remains authored data until it is copied for presentation.
		std::array<ShaderLensState, MAX_SCENE_SHADER_LENSES> ShaderLenses{};
		// Number of leading entries in ShaderLenses selected for this presentation frame.
		size_t ShaderLensCount = 0;

		// Wormhole mouth pairs, resolved like the lenses so a renderer never
		// reads the instance tree. Same-world only for now.
		std::array<WormholeState, MAX_SCENE_WORMHOLES> Wormholes{};
		// Number of leading entries in Wormholes selected for this presentation frame.
		size_t WormholeCount = 0;
		// Parked riders of those pairs, drawn through the lens rather than in place.
		std::array<WormholeRiderState, MAX_SCENE_WORMHOLE_RIDERS> WormholeRiders{};
		size_t WormholeRiderCount = 0;
		// The active camera's throat state when it is itself a rider.
		WormholeEyeState WormholeEye{};
	};

	// Resolves the `Lighting` service into the values a renderer consumes.
	//
	// The solar arc is an equinox arc. `ClockTime` supplies the hour angle and
	// `GeographicLatitude` supplies the noon elevation; a date is deliberately
	// not invented when the service carries none.
	//
	// Post effects (bloom, depth of field, god rays, stars, fog) are the first
	// of each kind beneath `Lighting`, as `EnvironmentOf` finds its providers.
	// Parts, models and rigs there are storage and are not entered.
	//
	// @param store The world.
	// @return Its resolved lighting, or the legacy defaults when it has no
	//         `Lighting` service.
	// @since v0.16
	WorldLighting LightingOf(const ecs::Store &store);
}
