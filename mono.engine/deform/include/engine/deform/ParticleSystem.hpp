#pragma once

// An XPBD particle system: the solver under cloth lattices and soft bodies.
//
// Particles carry a position, the position one substep ago, and an inverse
// mass (0 is immovable). Links hold two particles at a rest length with a
// compliance (0 is rigid; larger gives more). Anchors pull a particle to a
// target each substep; strength 1 pins it there. Colliders push particles out
// to `Thickness` from their surface. Volumes keep a tetrahedron's volume, which
// is what makes a soft body hold its shape; clusters keep a lump's shape, which
// is what makes soft tissue jiggle as one.
//
//     ParticleSystem system;
//     const uint32_t a = system.AddParticle(p, 1.0f);
//     system.Links.push_back({a, b, rest, compliance, LinkKind::Stretch});
//     system.Step(dt, settings, colliders);
//
// Deterministic: every loop runs in index order, and nothing reads a clock.
//
// @tier L9 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace engine::deform {

	using core::CFrame;
	using core::Vector3;

	enum class LinkKind : uint8_t {
		// Along the lattice's rows and columns.
		Stretch,
		// Across a cell's diagonal.
		Shear,
		// Over two cells: resists folding.
		Bend,
		// Between two lattices joined at an edge.
		Seam,
		// A long-range limit: only pulls when longer than its rest.
		Tether,
	};

	// A distance constraint holding particles A and B at `Rest`.
	struct Link {
		uint32_t A = 0;
		uint32_t B = 0;
		float Rest = 0.0f;
		float Compliance = 0.0f;
		LinkKind Kind = LinkKind::Stretch;
		// A torn link no longer holds.
		bool Torn = false;
	};

	// Pulls one particle toward a target each substep.
	struct Anchor {
		uint32_t Particle = 0;
		Vector3 Target;
		// 1 pins the particle on the target; less pulls it that fraction of the
		// way each substep.
		float Strength = 1.0f;
	};

	// Four particles whose signed volume is held at `Rest`.
	struct Volume {
		uint32_t Particles[4] = {};
		float Rest = 0.0f;
		float Compliance = 0.0f;
	};

	// A lump of particles that keeps its own shape: each substep its free
	// members are pulled toward the cluster's current centre plus their
	// offset in `Shape`, by `Share` (translational shape matching).
	struct Cluster {
		std::vector<uint32_t> Members;
		// Each member's place about the cluster's centre, in member order.
		std::vector<Vector3> Shape;
		float Share = 0.5f;
	};

	enum class ColliderShape : uint8_t {
		Sphere,
		Capsule,
		Box,
		// The half-space below `Frame`'s up vector.
		Plane,
	};

	// A shape that pushes particles out of it, passed to ParticleSystem::Step.
	struct Collider {
		ColliderShape Shape = ColliderShape::Sphere;
		CFrame Frame;
		// Box half-extents; for a sphere or capsule, X is the radius and Y the
		// capsule's half-length along the frame's up vector.
		Vector3 Size;
	};

	// Forces, damping, substeps and contact rules for one ParticleSystem::Step.
	struct Settings {
		Vector3 Gravity{0.0f, -196.2f, 0.0f};
		Vector3 Wind;
		// How far a particle settles toward still air, per second, by drag.
		float WindDrag = 0.0f;
		// Velocity kept per second (1 keeps all of it).
		float Damping = 0.98f;
		int Substeps = 4;
		int Iterations = 1;
		// How far particles stay from colliders and from each other.
		float Thickness = 0.05f;
		// Tangential velocity a collider removes on contact, 0 to 1.
		float Friction = 0.3f;
		// Stretch past which a Stretch or Seam link tears (1.5 is half again
		// its rest length). 0 never tears.
		float TearStretch = 0.0f;
		bool SelfCollision = false;
	};

	// The particles and constraints of one cloth group or soft body, and the solver step.
	class ParticleSystem {
	  public:
		std::vector<Vector3> Positions;
		std::vector<Vector3> Previous;
		std::vector<float> InverseMasses;
		// Where each particle was built; self collision ignores pairs that
		// started within two thicknesses plus their link length.
		std::vector<Vector3> RestPositions;
		std::vector<Link> Links;
		std::vector<Anchor> Anchors;
		std::vector<Volume> Volumes;
		std::vector<Cluster> Clusters;

		uint32_t AddParticle(const Vector3 &position, float inverseMass);

		// Adds a link at the particles' current distance.
		void Connect(uint32_t a, uint32_t b, float compliance, LinkKind kind);

		// Advances `dt` seconds in `settings.Substeps` substeps. Returns how
		// many links tore.
		size_t Step(float dt, const Settings &settings, std::span<const Collider> colliders);

		// Moves every particle by `offset` without giving it velocity.
		void Translate(const Vector3 &offset);

		size_t Count() const {
			return Positions.size();
		}

	  private:
		void Substep(float h, const Settings &settings, std::span<const Collider> colliders);
		void CollideSelf(float thickness);
		// Inverse masses with pinned particles zeroed, for one substep.
		std::vector<float> Weights;
		std::vector<uint32_t> Neighbours;
		std::vector<uint32_t> NeighbourStart;
		size_t NeighbourLinks = SIZE_MAX;
	};

	// The surface point nearest `point` on `collider` and the outward normal
	// there, with `depth` > 0 when `point` is inside it.
	void ClosestOnCollider(
		const Collider &collider, const Vector3 &point, Vector3 &surface, Vector3 &normal, float &depth
	);
}
