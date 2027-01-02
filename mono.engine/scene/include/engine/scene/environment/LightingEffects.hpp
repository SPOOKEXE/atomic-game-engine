#pragma once

// Authored post-processing and distance fog beneath the Lighting service.
// Each instance contributes only while it is the first provider of its kind
// in Lighting's descendant order. The renderer receives resolved copies.
//
// @tier L7 · shared

#include <engine/core/types/Color3.hpp>

#include <cstdint>

namespace engine::scene {
	// Bright HDR radiance spread over nearby display pixels.
	struct BloomEffect {
		// Bloom contribution strength; zero disables the pass.
		float Intensity = 0.0f;

		// HDR brightness above which pixels contribute to bloom.
		float Threshold = 1.0f;

		// How far the light spreads, in display pixels. About three quarters of it is the
		// spread's standard deviation.
		float Radius = 6.0f;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};

	// Camera depth blur outside the sharp range.
	struct DepthOfFieldEffect {
		// Blur strength from zero to one; zero disables the pass.
		float Intensity = 0.0f;

		// Camera distance to the center of the sharp range, in world units.
		float FocusDistance = 24.0f;

		// Sharp distance on either side of FocusDistance, in world units.
		float FocusRange = 8.0f;

		// Blur sampling radius, in display pixels.
		float Radius = 6.0f;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};

	// Screen-space shafts from the visible sun.
	struct GodRaysEffect {
		// Shaft contribution strength; zero disables the pass.
		float Intensity = 0.0f;

		// HDR brightness above which sampled pixels contribute to shafts.
		float Threshold = 1.0f;

		// Maximum shaft sampling distance, in display pixels.
		float Radius = 48.0f;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};

	// Point stars drawn per pixel behind everything in the sky pass. They never
	// reach reflections or the generated environment image.
	struct StarsEffect {
		// Fraction of sky grid cells that hold a star, from zero to one.
		float Density = 0.35f;

		// Star radius in screen pixels, independent of resolution.
		float Size = 1.5f;

		// HDR intensity of a star's core.
		float Brightness = 2.0f;

		// Base star tint.
		core::Color3 Color{0.85f, 0.9f, 1.0f};

		// Per-star warm and cool tint spread, from zero to one.
		float ColorVariation = 0.3f;

		// Per-star brightness flicker over time, from zero to one.
		float Twinkle = 0.2f;

		// Sine of the elevation where stars start fading out towards the horizon.
		float HorizonFade = 0.08f;

		// Selects the star layout.
		uint32_t Seed = 1;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};

	// Curtains of aurora drawn per pixel behind the clouds in the sky pass. Like the stars they
	// give no light to the world and never reach reflections.
	struct AuroraEffect {
		// HDR intensity of the brightest curtains.
		float Brightness = 1.0f;

		// How much of the sky has curtains, from zero to one.
		float Cover = 0.6f;

		// How fast they drift and flicker; zero holds them still.
		float Speed = 1.0f;

		// The light of the lower edge.
		core::Color3 Color{0.1f, 1.0f, 0.42f};

		// The light of the top, which only the strong parts reach.
		core::Color3 CrownColor{0.55f, 0.12f, 0.9f};

		// Selects the layout of the curtains.
		uint32_t Seed = 1;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};

	// The clearest haze a `FogEffect` may have, in metres.
	inline constexpr float MAXIMUM_HAZE_DISTANCE = 100000000.0f;

	// Distance fade: a line from `Start` to `End`, or haze over `HazeDistance`. A missing or
	// disabled instance uses the far no-fog range.
	struct FogEffect {
		// Fog tint applied at the far end of the fade.
		core::Color3 Color{0.0f, 0.0f, 0.0f};

		// Camera distance where fog begins, in world units.
		float Start = 0.0f;

		// Camera distance where fog reaches full strength, in world units.
		float End = 100000.0f;

		// Above zero, haze in place of that line: past `Start` its share is
		// 1 - exp(-metres / HazeDistance), and `End` plays no part.
		float HazeDistance = 0.0f;

		// Apply this row; first provider wins even when disabled.
		bool Enabled = true;

		// Reserved padding; keep these bytes zero.
		uint8_t Reserved[3] = {};
	};
}
