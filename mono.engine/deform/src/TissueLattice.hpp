#pragma once

// Soft tissue on lattices (`SoftTissueRegion.Resolution`): each region is a
// grid of particles over its sphere's box, kept where cells hold surface, and
// the drawn vertices inside it are embedded in its cells by trilinear
// weights. Only the lattices are simulated; a vertex outside every region
// follows its part exactly, and one near a region's edge blends between.
//
// Each kept cell is a cluster that turns and squashes as one (rotational
// shape matching), the region keeps its summed volume, its nodes are pulled
// toward where the region's bone carries them (plus a rest offset blended by
// gravity's direction in the bone's frame), and their free motion is scaled
// along the bone's axes (Anisotropy) and as a whole (Support).
//
// @tier L9 · shared

#include <engine/deform/ParticleSystem.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace engine::deform::detail {

	// One region as authored, in world terms for this step.
	struct TissueRegionInput {
		// The frame the region moves with: its bone's, or the part's.
		CFrame Frame;
		Vector3 Centre;
		float Radius = 1.0f;
		float Softness = 0.8f;
		float Jiggle = 0.5f;
		float Volume = 0.0f;
		float Squash = 0.0f;
		Vector3 Anisotropy{1.0f, 1.0f, 1.0f};
		int32_t Resolution = 6;
	};

	struct TissueRegion {
		std::vector<uint32_t> Nodes;
		// Each node's place in the region's frame at rest.
		std::vector<Vector3> Local;
		float Strength = 0.2f;
		Vector3 Anisotropy{1.0f, 1.0f, 1.0f};
		// Where each node's target was last step, and the frame then.
		std::vector<Vector3> LastTargets;
		std::optional<CFrame> Reference;
		// Rest offsets by gravity direction (in the region's frame), per node.
		std::vector<std::pair<Vector3, std::vector<Vector3>>> Offsets;
	};

	// How one drawn vertex hangs in the lattices.
	struct TissueEmbed {
		std::array<uint32_t, 8> Nodes{};
		std::array<float, 8> Weights{};
		// 0 follows the part exactly, 1 follows the lattice fully.
		float Blend = 0.0f;
	};

	struct TissueLattice {
		std::vector<TissueRegion> Regions;
		std::vector<TissueEmbed> Embeds;
		// Every node's target this step (its rest place plus its rest offset),
		// and its rest place alone, by particle.
		std::vector<Vector3> Targets;
		std::vector<Vector3> Places;
	};

	// Builds every region's lattice into `system` (which it clears) from the
	// drawn vertices where the part puts them now. `mass` is shared by all
	// nodes; `stiffness` 0 to 1 holds the cell edges.
	void BuildTissueLattice(
		ParticleSystem &system,
		TissueLattice &lattice,
		std::span<const Vector3> rest,
		std::span<const TissueRegionInput> regions,
		float mass,
		float stiffness,
		float recovery
	);

	// Sets this step's anchors: each node pulled toward its region's frame
	// times its rest place, plus its rest offset for `gravity`.
	void AnchorTissueLattice(
		ParticleSystem &system,
		TissueLattice &lattice,
		std::span<const TissueRegionInput> regions,
		const Vector3 &gravity
	);

	// After the step: each node's free motion (its offset from its target)
	// scaled by its region's Anisotropy along the region's frame, and by
	// `support`.
	void ShapeTissueMotion(
		ParticleSystem &system,
		const TissueLattice &lattice,
		std::span<const TissueRegionInput> regions,
		float support
	);

	// Each drawn vertex: where the part puts it, moved by its blend of the
	// lattice's give around it (each node against its rest place, so a rest
	// offset shows).
	void EmbedTissue(
		const ParticleSystem &system,
		const TissueLattice &lattice,
		std::span<const Vector3> posed,
		std::vector<Vector3> &out
	);
}
