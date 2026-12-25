#pragma once

// Which mesh particles a picture leaves out when all of them are too many triangles, or
// cover it too often.
// Free of the device, so it is tested without one.

#include <cstdint>
#include <span>
#include <vector>

namespace engine::render {
	// The most triangles of mesh particles one picture draws. The view, its sun shadow
	// and each mirror are a picture each. Two for each pixel of a 1920x1080 picture, and
	// about half a millisecond a picture on an RTX 4090.
	inline constexpr uint64_t MAXIMUM_MESH_PARTICLE_TRIANGLES = 4'000'000;

	// One emitter a picture sees.
	struct MeshParticleShare {
		// Metres from the eye.
		float Distance = 0.0f;
		// Triangles of one particle, near and far. Equal without a mesh for afar.
		uint32_t NearTriangles = 0;
		uint32_t FarTriangles = 0;
		// Whether it draws the mesh for afar, and how many of its particles are drawn.
		// Brought down by `LimitMeshParticles`.
		//@{
		bool Far = false;
		uint32_t Count = 0;
		//@}
		// Screens one of its particles covers. See `presentation/ParticleCover.hpp`.
		float Screens = 0.0f;
		// The share of `Count` that is thinned out, told by `ThinMeshParticles`.
		float Gone = 0.0f;
	};

	// What a picture over its limit did without.
	struct MeshParticleCut {
		// Particles not drawn.
		uint64_t Gone = 0;
		// Particles whose emitter took its mesh for afar early, before any were left out.
		uint64_t MadeFar = 0;
	};

	// Brings the shares down to `limit` triangles. The furthest emitters take their mesh
	// for afar first, and only when none has a cheaper one left do the furthest lose
	// particles. What one emitter loses changes little by little as the eye moves.
	//
	// @param order Scratch, kept by the caller so that a busy view allocates nothing.
	MeshParticleCut
	LimitMeshParticles(std::span<MeshParticleShare> shares, uint64_t limit, std::vector<uint32_t> &order);

	// Thins out the emitters that cover the most, so that all of them cover `limit` screens at
	// most. Those that cover little keep all they have. After `LimitMeshParticles`.
	//
	// @param screens, scratch Kept by the caller for the same reason.
	// @return Particles not drawn.
	uint64_t ThinMeshParticles(
		std::span<MeshParticleShare> shares,
		float limit,
		std::vector<float> &screens,
		std::vector<float> &scratch
	);
}
