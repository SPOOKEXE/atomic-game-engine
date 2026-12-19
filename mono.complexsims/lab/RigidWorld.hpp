#pragma once

// The lab's bodies and its toy rigid world.
//
// **This is not the engine's physics.** The engine moves parts with its AVBD
// solver (mono.engine/physics): contacts between bodies, joints, sleeping,
// swept collision. This world only adds gravity, integrates, and holds spheres
// and boxes above one ground plane. A result that depends on what a body does
// after the cloth lets go of it (a floor bounce, a body against a post) must
// be checked again in the engine.

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <glm/gtc/quaternion.hpp>

#include <optional>
#include <vector>

namespace complexsims {

	using engine::core::CFrame;
	using engine::core::Vector3;

	enum class BodyShape : uint8_t { Sphere, Box };

	// A rigid part: what `scene::Transform`, `Collider`, `RigidBody` and
	// `Motion` hold for one part in the engine, flattened.
	struct Body {
		BodyShape Shape = BodyShape::Sphere;
		// Half extents. A sphere's radius is X.
		Vector3 Half{0.5f, 0.5f, 0.5f};
		// The mass an impulse is divided by (the engine's `scene::MassOf`,
		// which a part without custom physical properties takes from
		// `RigidBody::Mass`, 1 by default).
		float Mass = 1.0f;
		Vector3 Position;
		glm::quat Orientation{1.0f, 0.0f, 0.0f, 0.0f};
		Vector3 Velocity;
		Vector3 AngularVelocity;
		// Never moved by the world or pushed by cloth; a scenario may still
		// move it by hand (a kinematic driver, as a script moves a part).
		bool Anchored = false;
		// Whether cloth meets it at all (the engine's CanCollide / Trigger).
		bool Collides = true;
		// A part's own friction, mixed with the cloth's by their geometric
		// mean; below 0 the cloth's alone (no custom physical properties).
		float Friction = -1.0f;

		CFrame Frame() const {
			return CFrame(Position, Orientation);
		}
		// One over its inertia about its own axes, solid sphere or box.
		Vector3 InverseInertia() const;
	};

	// Gravity, integration and one ground plane.
	struct RigidWorld {
		std::vector<Body> Bodies;
		// The engine's `scene::Gravity` default, which is what its parts fall
		// at in the deform cases: 9.81, while a ClothGroup's own default is
		// 196.2 (cloth-remake.md's "gravity mismatch" row). Kept, so the lab's
		// numbers line up with the engine's cases.
		Vector3 Gravity{0.0f, -9.81f, 0.0f};
		// The ground's height, or none for empty space.
		std::optional<float> Ground;
		// Coulomb friction of the ground against a body.
		float GroundFriction = 0.4f;

		// Semi-implicit Euler for every free body, then the ground: a body
		// below it is lifted out and loses its speed into it, and friction
		// takes its sliding speed (no bounce, no torque from the contact).
		void Step(float dt);
	};
}
