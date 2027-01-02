#pragma once

// A placed participating medium for the renderer.
//
// It is the component of a `FogVolume`: deliberately just authored density data and a transform. The
// renderer resolves it into a value payload before recording, so physics and
// gameplay never gain a rendering dependency and no world pointer crosses the
// presentation boundary.
//
// @tier L7 · shared

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Color3.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>
#include <engine/scene/environment/WeatherVortex.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {

	// The density boundary of a placed medium. The default box preserves the
	// usual room fog use case, while an ellipsoid gives authors a smooth bounded
	// cloud without a mesh or a special renderer.
	enum class VolumeShape : uint8_t {
		Box = 0,
		Ellipsoid = 1,
	};

	// Which sample of a field source scales a volume's density, and its unit:
	// fog extinction per kilometre, vapour in grams per kilogram, condensate in
	// grams per cubic metre, precipitation in millimetres per hour, or airborne
	// debris from 0 to 1.
	enum class VolumeChannel : uint8_t {
		Fog = 0,
		Humidity = 1,
		Condensate = 2,
		Rain = 3,
		Debris = 4,
	};

	// On a `FogVolume`: a field source (a `WeatherCompute`) whose sample at the
	// volume's centre scales its density every tick, as `Scale` times the
	// channel's value. Unset, the authored density applies alone. The sample
	// is canonical, so server and client compute the same factor and nothing
	// replicates per tick.
	//
	// A `WeatherVortex` source shapes the medium instead: density follows that
	// vortex's cloud, or its debris with the `Debris` channel, at every point
	// inside the bounds, and the volume's position is an offset from the
	// vortex's moving foot.
	//
	// @since v0.26
	struct VolumeSource {
		ecs::Entity Source;
		float Scale = 1.0f;
		VolumeChannel Channel = VolumeChannel::Fog;

		// Explicit padding, for the reason `Components.hpp` opens with.
		uint8_t Reserved[3] = {};
	};

	// The factor `ResolveVolumes` multiplies a sourced volume's density by,
	// derived each tick from its `VolumeSource`. Never saved or replicated.
	//
	// @since v0.26
	struct VolumeFieldSample {
		float Factor = 1.0f;
	};

	// One authored local volume. Density is procedurally varied by the renderer
	// today, but the bounds, extinction and scattering terms are resource data
	// rather than renderer-specific cloud controls.
	struct Volume {
		// Scattered light colour before density and extinction are applied.
		core::Color3 Colour{0.82f, 0.86f, 0.92f};
		// Local half-size in metres for the box or ellipsoid boundary.
		core::Vector3 HalfExtent{12.0f, 8.0f, 12.0f};
		// Base participating-medium density in local volume space.
		float Density = 0.18f;
		// Per-distance light loss through the medium.
		float Extinction = 0.45f;
		// Edge density fade, where zero keeps a hard authored boundary.
		float Falloff = 0.0f;
		// Local-space frequency of procedural density variation.
		float NoiseScale = 0.18f;
		// Amplitude of procedural density variation.
		float NoiseStrength = 0.7f;
		// Maximum view-ray integration steps through this volume.
		uint32_t Steps = 24;
		// Maximum shadow-ray integration steps through this volume.
		uint32_t ShadowSteps = 8;
		// Stable procedural-noise seed.
		uint32_t Seed = 1;
		// Boundary geometry used to test local volume membership.
		VolumeShape Shape = VolumeShape::Box;
		// Whether the volume contributes to resolved presentation state.
		bool Enabled = true;
		// Explicit padding retained for the fixed presentation record layout.
		uint8_t Reserved[2] = {};
		// How far light spreads through the medium, 0 to 1: lit edges glow toward the light and
		// a lamp brightens the medium around it, past what stands in its way.
		float Scattering = 0.0f;
	};

	// The fixed-size snapshot a renderer receives for one authored volume.
	// `Frame` remains an engine value, not a pointer into the world.
	struct VolumeState {
		// World transform of the authored local boundary.
		core::CFrame Frame;
		// Resolved scattered-light colour.
		core::Color3 Colour{0.82f, 0.86f, 0.92f};
		// Resolved local half-size in metres.
		core::Vector3 HalfExtent{12.0f, 8.0f, 12.0f};
		// Resolved base medium density.
		float Density = 0.18f;
		// Resolved per-distance light loss.
		float Extinction = 0.45f;
		// Resolved edge density fade.
		float Falloff = 0.0f;
		// Resolved procedural density frequency.
		float NoiseScale = 0.18f;
		// Resolved procedural density amplitude.
		float NoiseStrength = 0.7f;
		// Resolved view-ray integration limit.
		uint32_t Steps = 24;
		// Resolved shadow-ray integration limit.
		uint32_t ShadowSteps = 8;
		// Resolved stable procedural-noise seed.
		uint32_t Seed = 1;
		// Resolved boundary geometry.
		VolumeShape Shape = VolumeShape::Box;
		// Resolved spread of light through the medium.
		float Scattering = 0.0f;
		// The vortex whose cloud, or debris when `VortexDebris`, multiplies the density at every point.
		//@{
		std::optional<VortexField> Vortex;
		bool VortexDebris = false;
		//@}
		// Whether this snapshot slot contains an enabled volume.
		bool Enabled = false;
	};

	// Copies enabled placed volumes into `out` in stable entity order. The fixed
	// cap makes the screen-space cost explicit and keeps the presentation copy
	// bounded regardless of authored hierarchy size. Both overloads skip a
	// volume marked `OutsideWorld` (see WorldMembership.hpp).
	size_t ResolveVolumes(const ecs::Store &store, std::span<VolumeState> out);

	// Where a picture is taken from, for choosing its volumes.
	struct VolumeSight {
		// One edge of the picture. A point is inside when `Normal . point + Distance` is not
		// below zero, and the normal is one metre long.
		struct Side {
			core::Vector3 Normal;
			float Distance = 0.0f;
		};

		core::Vector3 Eye;
		// The first `SideCount` are the picture's edges. None looks every way at once.
		//@{
		std::array<Side, 6> Sides{};
		size_t SideCount = 0;
		//@}
	};

	// Copies the enabled volumes that fill most of a picture into `out`, in entity order.
	//
	// Which volumes win depends on where the eye is and not on what else it sees, so a
	// medium the eye stands in or looks through stays while the eye turns. One that is a
	// little outside the picture gives way bit by bit, and where more compete than fit, the
	// density of the last ones in falls to nothing before they leave. So none pops.
	size_t ResolveVolumes(const ecs::Store &store, const VolumeSight &sight, std::span<VolumeState> out);
}
