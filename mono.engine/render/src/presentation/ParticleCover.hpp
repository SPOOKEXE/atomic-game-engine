#pragma once

// How many times the particles of a picture cover it, and which of them it leaves out when
// that is too often. Free of the device, so it is tested without one.
//
// Counted in whole screens and not in pixels, so that a scene keeps the same particles at
// every resolution.

#include <engine/core/types/AABB.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/graph/Frustum.hpp>

#include <glm/mat4x4.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace engine::render {
	// The most screens of particles one picture draws. The view, its sun shadow and each
	// mirror are a picture each.
	//@{
	// A solid that is hidden by another is still tested pixel by pixel, which by reckoning
	// takes an RTX 4090 up to a third of a millisecond a screen at 1920x1080.
	inline constexpr float MAXIMUM_MESH_PARTICLE_SCREENS = 32.0f;
	// Flat ones took it 0.007 ms a screen. Smoke is ten or twenty of them on purpose, so
	// this is far above any effect that is meant, and still under two milliseconds.
	inline constexpr float MAXIMUM_PARTICLE_SCREENS = 256.0f;
	//@}

	// How big the particles of one emitter are over their lives. Its curves alone say so, and
	// reading them is most of the work of placing an emitter, so one that only moved keeps this.
	struct ParticleSizes {
		static constexpr size_t AGES = 4;
		// Square metres of one particle, the mean of each quarter of its life.
		std::array<float, AGES> Areas{};
		// From its middle to its farthest corner at its widest. No number for sizes that are none.
		float Reach = 0.0f;
		// What the curves were read with.
		//@{
		float Widened = 0.0f;
		bool Solid = false;
		//@}

		static ParticleSizes Of(const effects::EmitterBlock &block);

		// Whether they hold for a block whose curves are still the same.
		bool Stand(const effects::EmitterBlock &block) const {
			return Widened == block.Widened && Solid == block.Solid;
		}
	};

	// Where the particles of one emitter are, told from its settings: a ball for each
	// quarter of their lives. It does not follow the clock, so nothing that is decided from
	// it flickers.
	struct ParticleCloud {
		static constexpr size_t AGES = ParticleSizes::AGES;
		struct Ball {
			// From the emitter.
			core::Vector3 Middle;
			float Radius = 0.0f;
			// Square metres of one particle.
			float Area = 0.0f;
		};
		std::array<Ball, AGES> Balls;
		// The middle of the emitter.
		core::Vector3 Place;
		// The means of the balls, for an emitter that covers little anyway. `Density` is that
		// of area over radius squared.
		//@{
		core::Vector3 Middle;
		float Radius = 0.0f;
		float Area = 0.0f;
		float Density = 0.0f;
		//@}
		// The box about all balls, from `Place`.
		core::AABB Box;
		// Whether the settings are numbers one can reckon with. If not, it covers nothing.
		bool Known = false;
	};

	ParticleCloud CloudOf(
		const effects::EmitterBlock &block,
		const effects::EmitterSpawnState &spawn,
		const ParticleSizes &sizes
	);
	inline ParticleCloud
	CloudOf(const effects::EmitterBlock &block, const effects::EmitterSpawnState &spawn) {
		return CloudOf(block, spawn, ParticleSizes::Of(block));
	}

	// The share of its square that a mesh with a box of these half extents covers, seen from all
	// sides: a splinter counts for much less than a cube.
	float MeshCover(const core::Vector3 &extent);

	// What a picture shows of the world, as far as it matters here.
	struct CoverView {
		explicit CoverView(const glm::mat4 &viewProjection);

		// The share of the picture one of so many particles covers, zero when it is out of
		// view and one at most.
		float ShareOf(const ParticleCloud &cloud) const;
		// The same without the edges of the picture, and at most half of it too little.
		float RoughShareOf(const ParticleCloud &cloud) const;
		// The screens `count` of them cover. Told roughly where it is a small part of `limit`,
		// as in a crowd of a hundred thousand sparks.
		float ScreensOf(const ParticleCloud &cloud, uint32_t count, float limit) const;
		// The screens that particles cover at most, wherever they are: `count` of them, with
		// the areas and the densities of their clouds summed over all of them.
		float MostOf(float count, float area, float density) const;
		// The same for clouds whose boxes all lie in `within`, which tells how near they come.
		float MostOf(float count, float area, float density, const core::AABB &within) const;

	  private:
		std::array<graph::Plane, 4> Sides;
		core::Vector3 Eye;
		core::Vector3 Ahead;
		std::array<core::Vector3, 16> Sights;
		// Pictures a square metre fills, at one metre or at any distance when `Flat`.
		float PerArea = 0.0f;
		// The share of all directions that the picture shows, and the angle to its corner.
		//@{
		float Sky = 0.0f;
		float Corner = 0.0f;
		//@}
		// Whether its rays are parallel, as the sun's are.
		bool Flat = false;
	};

	// The screens every emitter may cover so that all of them stay within `limit`: those
	// below it keep all they have, and those above it are thinned down to it. Infinite when
	// nothing has to go. It moves as smoothly as the numbers do, and does not ask for their
	// order.
	float CoverCeiling(std::span<const float> screens, float limit, std::vector<float> &scratch);

	// The share of an emitter's particles that goes, for a shader. `particle-thinning.glsl`
	// says which.
	inline float ThinnedShare(float screens, float ceiling) {
		return screens > ceiling ? 1.0f - ceiling / screens : 0.0f;
	}

	// How many of `count` that is.
	inline uint32_t ThinnedCount(uint32_t count, float gone) {
		return static_cast<uint32_t>(std::lround(static_cast<double>(count) * static_cast<double>(gone)));
	}
}
