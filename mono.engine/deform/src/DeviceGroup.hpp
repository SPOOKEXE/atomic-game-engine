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

	// One Spring lattice's links and how fast they lose their stretching
	// speed, per second.
	struct SpringDamper {
		uint32_t FirstLink = 0;
		uint32_t EndLink = 0;
		float RatePerSecond = 0.0f;
	};

	struct DeviceGroup {
		// What the device has now, or null.
		std::shared_ptr<const scene::DeviceClothSheet> Sheet;
		// How far the world's origin has moved the group since `Sheet`'s build.
		Vector3 Shift;
		// What the shape's particles and links were made from; a change makes
		// a new build, which the device starts afresh from.
		uint64_t Signature = 0;
		// What its links hold them to; a change makes a new shape of the same
		// build, whose particles the device keeps.
		uint64_t Tuning = 0;
		// The caller's count of times its links were sized again, and its
		// springs' damping, when `Tuning` was taken: a tick that changed
		// neither is not hashed again.
		uint64_t Tuned = 0;
		uint64_t Damping = 0;

		// Adds a step to the sheet, making its shape first if need be. False
		// when the device cannot solve it: too many shapes to meet, a particle
		// with two anchors, or links that take too many colours. `tuned` must
		// change whenever a link's rest, compliance or a tether does; one
		// built again must be sent to a new DeviceGroup.
		bool Send(
			uint64_t group,
			const ParticleSystem &system,
			const Settings &settings,
			uint64_t tuned,
			std::span<const SpringDamper> dampers,
			std::span<const Collider> colliders,
			float seconds
		);

		// Puts `system`'s particles where the device says they were.
		void Accept(ParticleSystem &system, scene::DeviceClothReturn &&moved) const;
	};

	// The shape the device solves `system` as, or null when it cannot. With
	// `edges`, its Stretch links are kept off shapes as segments too.
	std::shared_ptr<const scene::DeviceClothShape> DeviceShapeOf(
		const ParticleSystem &system, std::span<const SpringDamper> dampers = {}, bool edges = false
	);
}
