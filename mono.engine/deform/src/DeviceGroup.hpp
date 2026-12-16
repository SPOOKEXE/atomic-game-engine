#pragma once

// A cloth group while a graphics device solves it: what `deform` sends and what
// it makes of what comes back. See `engine/scene/deform/DeviceCloth.hpp`.

#include <engine/deform/ParticleSystem.hpp>
#include <engine/scene/deform/DeviceCloth.hpp>

#include <cstdint>
#include <memory>
#include <span>

namespace engine::deform::detail {
	// Studs a lattice's box reaches past where its particles last were known to
	// be, since they come back some frames late.
	inline constexpr float DEVICE_MARGIN = 2.0f;

	struct DeviceGroup {
		// What the device has now, or null.
		std::shared_ptr<const scene::DeviceClothSheet> Sheet;
		// How far the world's origin has moved the group since `Sheet`'s build.
		Vector3 Shift;
		// What the shape was made from; a change makes a new one.
		uint64_t Signature = 0;

		// Adds a step to the sheet, making its shape first if need be. False
		// when the device cannot solve it: too many shapes to meet, a particle
		// with two anchors, or links that take too many colours.
		bool Send(
			uint64_t group,
			const ParticleSystem &system,
			const Settings &settings,
			std::span<const Collider> colliders,
			float seconds
		);

		// Puts `system`'s particles where the device says they were.
		void Accept(ParticleSystem &system, scene::DeviceClothReturn &&moved) const;
	};

	// The shape the device solves `system` as, or null when it cannot.
	std::shared_ptr<const scene::DeviceClothShape> DeviceShapeOf(const ParticleSystem &system);
}
