#pragma once

// Light that has come off other surfaces: how it is looked for in the picture, and the boxes of
// probes a developer has baked it into. The guide is docs/engine/BOUNCED_LIGHT.md.
//
// @tier L7 · shared

#include <engine/core/Name.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Classes.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// How bounced light is traced in the picture, chosen per world on `Lighting`: not at all, at
	// half the lit image's resolution, or at full.
	//
	// @since v0.28
	enum class BouncedLightQuality : uint8_t {
		Off,
		Half,
		Full,
	};

	// `Lighting.BouncedLight`: a component of its own on the service for
	// `AmbientOcclusionSettings`' reasons. A service without one traces none.
	//
	// @since v0.28
	struct BouncedLightSettings {
		BouncedLightQuality Quality = BouncedLightQuality::Off;
	};

	// Resource, on a client: the quality its own scripts set, as a graphics menu does. Kept until the
	// server changes its row, which stays as it was sent. Never saved or sent.
	//
	// @since v0.28
	struct LocalBouncedLight {
		// The server's choice when this one was made, and what this player sees.
		BouncedLightQuality Authored = BouncedLightQuality::Off;
		BouncedLightQuality Value = BouncedLightQuality::Off;
	};

	// How bounced light is traced here: the player's own choice, or else the service's row.
	BouncedLightQuality BouncedLightOn(const ecs::Store &store, ecs::Entity lighting);

	// On a `LightProbeVolume`: a box of places, evenly apart, at which the light from all sides was
	// baked. Everything in the box is lit by the nearest of them in the place of the flat
	// `Ambient`, whether it stands still or moves.
	//
	// @since v0.28
	struct LightProbes {
		// The whole box, in metres, round the instance's place and turned with it.
		core::Vector3 Size{16.0f, 8.0f, 16.0f};
		// The metres between two probes that are asked for. `ProbeGridOf` says what they are.
		float Spacing = 2.0f;
		// Multiplies the baked light.
		float Intensity = 1.0f;
		// Metres inside the box's sides over which its light fades in.
		float Fade = 0.0f;
		// The picture the bake wrote, or invalid before there is one.
		core::Name Baked;
		bool Enabled = true;
	};

	inline constexpr uint32_t MAXIMUM_PROBES = 16384;
	inline constexpr float MINIMUM_PROBE_SPACING = 0.25f;
	inline constexpr float MAXIMUM_PROBE_SPACING = 100.0f;

	// Where the probes of a box stand: each in the middle of its own cell. A box as big as a room
	// therefore has none in the walls.
	struct ProbeGrid {
		// Along X, Y and Z, one or more each.
		std::array<uint32_t, 3> Counts{1, 1, 1};
		core::Vector3 Spacing;

		uint32_t Total() const {
			return Counts[0] * Counts[1] * Counts[2];
		}
		// One probe's place from the middle of the box, by its number: X first, then Y.
		core::Vector3 PlaceOf(uint32_t probe) const;
	};

	// The grid of a box. They stand no further apart than asked for, unless that would be more than
	// `MAXIMUM_PROBES`.
	ProbeGrid ProbeGridOf(const core::Vector3 &size, float spacing);

	// One baked box, resolved for a renderer.
	struct LightProbeState {
		core::CFrame Frame;
		core::Vector3 Size;
		std::array<uint32_t, 3> Counts{};
		float Intensity = 1.0f;
		float Fade = 0.0f;
		core::Name Baked;
	};

	// A box as it stands, baked or not.
	LightProbeState LightProbeStateOf(const core::CFrame &frame, const LightProbes &probes);

	inline constexpr size_t MAX_SCENE_LIGHT_PROBES = 16;

	// The enabled boxes that have been baked, those with the closest probes first, so that a room
	// counts before the street it stands in.
	//
	// @return How many of `out` were written.
	size_t ResolveLightProbes(const ecs::Store &store, std::span<LightProbeState> out);

	ecs::ClassId LightProbeVolumeClass();

	// Adds the components. Called by `RegisterSceneComponents`.
	void RegisterBouncedLightComponents();

	// Adds `BouncedLight` to the Lighting class.
	void RegisterBouncedLightProperties(ecs::ClassId lighting);

	// Registers `LightProbeVolume` under `pvInstance`.
	void RegisterLightProbeVolumeClass(ecs::ClassId pvInstance);
}
