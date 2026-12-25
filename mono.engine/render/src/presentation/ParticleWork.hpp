#pragma once

// Flat device work for particle simulation.
//
// One entry names one resident state row and its emitter block. The compute
// shader dispatches these entries as ordinary 64-wide lanes, so thousands of
// six-particle emitters do not each consume a mostly empty workgroup.

#include "presentation/ParticleCover.hpp"

#include <engine/core/types/AABB.hpp>
#include <engine/effects/ParticleSystem.hpp>
#include <engine/graph/Frustum.hpp>
#include <engine/render/Renderer.hpp>

#include <glm/mat4x4.hpp>

#include <cstdint>

namespace engine::render {

	struct ParticleWorkItem {
		uint32_t Block = 0;
		uint32_t StateRow = 0;
	};

	// Derived residency key. Authored revisions may change without changing
	// the flat work mapping, material groups or flipbook table membership.
	struct ParticleWorkBlock {
		uint32_t Index = 0;
		uint32_t First = 0;
		uint32_t Capacity = 0;
		uint32_t Frames = 0;
		bool Ready = false;
		bool VariableTiming = false;
		bool InvalidTiming = false;

		bool operator==(const ParticleWorkBlock &) const = default;
	};

	ParticleWorkBlock ParticleWorkBlockOf(const ParticleBatch &batch);
	bool ParticleLayoutMatches(
		std::span<const ParticleBatch> current,
		std::span<const ParticleBatch> prepared,
		std::span<const ParticleWorkBlock> work
	);

	// A conservative world-space box for every particle one emitter can draw.
	// `Cullable` is false when authored non-finite or amplifying values make a
	// finite upper bound impossible; callers must draw in that case.
	struct ParticleDrawBounds {
		core::AABB Bounds;
		bool Cullable = false;
	};

	// The conservative host-side culling state for one resident emitter block.
	// Parameter changes cannot immediately discard the old bound because particles
	// already alive keep their old spawn motion. Once their maximum lifetime has
	// elapsed, only particles described by the new bound can remain.
	struct ParticleCullRecord {
		core::AABB Bounds;
		uint32_t Generation = 0;
		uint32_t Revision = 0;
		uint32_t CurveRevision = 0;
		double CullableAfter = 0.0;
		bool Cullable = false;
		// Where its particles are, and until when some of them were placed somewhere else, so
		// that nobody here knows what they cover.
		//@{
		ParticleCloud Cloud;
		double ElsewhereUntil = 0.0;
		//@}

		// Its cloud, or null while that says nothing.
		const ParticleCloud *CloudAt(double simulatedSeconds) const {
			return Cloud.Known && simulatedSeconds >= ElsewhereUntil ? &Cloud : nullptr;
		}

		void Observe(
			const ParticleDrawBounds &candidate,
			uint32_t generation,
			uint32_t revision,
			uint32_t curveRevision,
			float maximumLifetime,
			double simulatedSeconds
		);

		bool Matches(uint32_t generation, uint32_t revision, uint32_t curveRevision) const {
			return Generation == generation && Revision == revision && CurveRevision == curveRevision;
		}

		bool Ready(double simulatedSeconds) const {
			return Cullable && simulatedSeconds >= CullableAfter;
		}
	};

	// Names the host inputs that determine particle visibility and folded draw
	// runs. Device simulation may advance without invalidating this plan because
	// its host bounds stay conservative until `RebuildAfter`.
	struct ParticleDrawPlanStamp {
		glm::mat4 ViewProjection{1.0f};
		uint64_t LayoutRevision = 0;
		uint64_t ResidentRevision = 0;
		double RebuildAfter = 0.0;
		bool Valid = false;

		bool Reusable(
			const glm::mat4 &viewProjection,
			uint64_t layoutRevision,
			uint64_t residentRevision,
			double simulatedSeconds
		) const;
	};

	ParticleDrawBounds BoundsForParticleDraw(
		const effects::EmitterBlock &block, const effects::EmitterSpawnState &spawn, float zOffset = 0.0f
	);

	bool ParticleDrawVisible(const core::AABB &bounds, bool cullable, const graph::Frustum &frustum);

	constexpr uint32_t ParticleWorkgroups(uint32_t workItems) {
		return (workItems + 63u) / 64u;
	}

	// A submitted presentation advances the resident pool by the time the host
	// accumulated since its last submission. `PrepareParticles` prevents another
	// dispatch for the same world in one renderer frame; a source revision only
	// describes authored inputs and must not freeze a static emitter.
	constexpr float ParticleStepDelta(float presentedDelta, float carriedDelta) {
		return carriedDelta + presentedDelta;
	}
}
