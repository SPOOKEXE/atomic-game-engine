#pragma once

// The colour of the sun, and how far and how finely its shade is drawn: what is too small for a
// shadow map and what is too far away for one. The guide is docs/engine/SUN_SHADOWS.md.

#include <engine/core/types/Color3.hpp>
#include <engine/ecs/Classes.hpp>

namespace engine::scene {
	// `ContactShadowLength`, `MicroShadows`, `ShadowDistance` and `FineShadowDistance` of
	// `Lighting`: a component of its own on the service for `AmbientOcclusionSettings`' reasons. A service
	// without one has these defaults, which draw what worlds drew before there was a choice.
	//
	// @since v0.28
	struct SunShadowSettings {
		// Metres the picture is searched towards the sun for what shades a surface, or 0.
		float ContactLength = 0.0f;
		// How much of the sun the hollows a material's occlusion map knows of lose, 0 to 1.
		float MicroShadows = 0.0f;
		// Metres from the eye within which plants cast shade.
		float Distance = 512.0f;
		// Metres from the eye within which the sun has a map of small texels, or 0.
		float FineDistance = 0.0f;

		bool operator==(const SunShadowSettings &) const = default;
	};

	// `Lighting.SunColor`, by which the sun's light is multiplied: gold in the evening. A component
	// of its own on the service, which is white without one.
	//
	// @since v0.28
	struct SunTintSettings {
		core::Color3 Color{1.0f, 1.0f, 1.0f};

		bool operator==(const SunTintSettings &) const = default;
	};

	inline constexpr float MAXIMUM_CONTACT_LENGTH = 8.0f;
	inline constexpr float MINIMUM_SHADOW_DISTANCE = 64.0f;
	inline constexpr float MAXIMUM_SHADOW_DISTANCE = 4096.0f;
	inline constexpr float MINIMUM_FINE_SHADOW_DISTANCE = 4.0f;
	inline constexpr float MAXIMUM_FINE_SHADOW_DISTANCE = 64.0f;

	// Settings with every number in the range its property documents, and the default for one that
	// is none.
	SunShadowSettings ClampedSunShadows(SunShadowSettings settings);

	// A colour with no channel below zero, and white for one that has a channel that is no number.
	core::Color3 ClampedSunColor(const core::Color3 &color);

	// Adds the components. Called by `RegisterSceneComponents`.
	void RegisterSunComponents();

	// Adds the properties to the Lighting class.
	void RegisterSunProperties(ecs::ClassId lighting);
}
