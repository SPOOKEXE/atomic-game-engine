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

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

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
	// finite upper bound impossible; callers must draw in that case. `Speed` is what none of
	// them is faster than.
	struct ParticleDrawBounds {
		core::AABB Bounds;
		bool Cullable = false;
		float Speed = 0.0f;

		// What living particles obey as well as new ones. A box about a place the emitter has
		// left holds only while this is as it was.
		struct Pull {
			core::Vector3 Acceleration;
			float Force = 0.0f;
			float MaxSpeed = 0.0f;
			float Size = 0.0f;
			bool Locked = false;

			bool operator==(const Pull &) const = default;
		} Obeyed{};

		// How much wider the box has to be on each side if the emitter turns with particles that
		// are locked to it, since they keep what they fell so far in its directions.
		float Turned = 0.0f;
	};

	// Where particles can be, as time goes by. When an emitter moves, those it had stay behind,
	// and `Bounds`, which is about the emitter as it is now, has all of them only from
	// `CullableAfter` on. `Held` is about the places it was at as well, and good from
	// `HeldAfter` on.
	struct ParticlePlace {
		core::AABB Bounds;
		core::AABB Held;
		double CullableAfter = 0.0;
		double HeldAfter = std::numeric_limits<double>::infinity();
		bool Cullable = false;

		// The box that has all of them at that second, or null while there is none.
		const core::AABB *At(double simulatedSeconds) const {
			if (!Cullable) return nullptr;
			return simulatedSeconds >= CullableAfter ? &Bounds
				   : simulatedSeconds >= HeldAfter	 ? &Held
													 : nullptr;
		}

		// The second at which `At` answers with another box.
		double Next(double simulatedSeconds) const {
			if (!Cullable || simulatedSeconds >= CullableAfter)
				return std::numeric_limits<double>::infinity();
			return simulatedSeconds >= HeldAfter ? CullableAfter : std::min(HeldAfter, CullableAfter);
		}

		// Folds the places of a list into this one, at a second none of them is asked before.
		void Join(const ParticlePlace &other, bool first, double simulatedSeconds);
	};

	// The conservative host-side culling state for one resident emitter block.
	// Parameter changes cannot immediately discard the old bound because particles
	// already alive keep their old spawn motion. Once their maximum lifetime has
	// elapsed, only particles described by the new bound can remain.
	struct ParticleCullRecord : ParticlePlace {
		uint32_t Generation = 0;
		uint32_t Revision = 0;
		uint32_t CurveRevision = 0;
		float Speed = 0.0f;
		float Lifetime = 0.0f;
		ParticleDrawBounds::Pull Obeyed;
		// `Held` in two parts, so that it forgets while the emitter keeps moving: the places
		// since the last turn, and those before. At `TurnAt` all born at the latter are gone.
		//@{
		core::AABB Since;
		core::AABB Before;
		double TurnAt = 0.0;
		//@}
		// Where its particles are, and until when some of them were placed somewhere else, so
		// that nobody here knows what they cover.
		//@{
		ParticleCloud Cloud;
		double ElsewhereUntil = 0.0;
		ParticleSizes Sizes;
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

		// Spreads what was observed for the emitter alone to all places its particles can have
		// when it lays them along those of `source`. Once after every observation.
		void Follow(
			const ParticleCullRecord &source,
			const effects::EmitterBlock &block,
			const effects::EmitterSpawnState &spawn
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
		const effects::EmitterBlock &block,
		const effects::EmitterSpawnState &spawn,
		const ParticleSizes &sizes,
		float zOffset = 0.0f
	);
	inline ParticleDrawBounds BoundsForParticleDraw(
		const effects::EmitterBlock &block, const effects::EmitterSpawnState &spawn, float zOffset = 0.0f
	) {
		return BoundsForParticleDraw(block, spawn, ParticleSizes::Of(block), zOffset);
	}

	// Whether some of what is in the box can be seen. Null is always drawn.
	bool ParticleDrawVisible(const core::AABB *bounds, const graph::Frustum &frustum);

	// How near to the eye and how far from it the particles of a draw can be. Left as it is it
	// says nothing.
	struct ParticleReach {
		float Nearest = -std::numeric_limits<float>::infinity();
		float Farthest = std::numeric_limits<float>::infinity();

		static ParticleReach Of(const core::AABB &bounds, const core::Vector3 &eye);
	};

	// The order in which the flat draws of a picture cover each other. They keep the order they
	// are told in, which changes the state seldom, but one that lies wholly beyond another is
	// drawn before it. Told by the way from the eye and not by the depth, so turning the camera
	// changes nothing.
	class ParticleDrawOrder {
	  public:
		// One for each draw, to be filled in before `Settle`.
		std::vector<ParticleReach> Reaches;
		// The draws, first to last.
		std::vector<uint32_t> Draws;

		// Costs the square of the number of draws at worst, and nothing much while none lies
		// wholly beyond another.
		void Settle();

	  private:
		std::vector<uint32_t> Waiting;
		std::vector<uint8_t> Drawn;
	};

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
