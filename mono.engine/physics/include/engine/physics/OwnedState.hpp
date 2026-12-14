#pragma once

// What a host checks before a player's word about a body it owns stands.
//
// A player who owns an assembly (`scene::SetNetworkOwner`) may send its state.
// The host runs `Begin`, writes what arrived and runs `Check`, which looks at
// each assembly as one thing: if any part of it is not plausible, every part
// goes back to where the server had it, and the corrected rows replicate. A
// player corrected too often loses the whole assembly in one step.
//
// The host simulates owned bodies all the while, so its own state is what a
// claim is held against.
//
// @tier L8 · shared

#include <engine/ecs/Entity.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Ownership.hpp>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::physics {

	// What a claim may say, per part.
	//
	// @since v0.27
	struct OwnedStateLimits {
		// Metres per second, and radians per second.
		//@{
		float Speed = 200.0f;
		float Spin = 200.0f;
		//@}

		// How fast the velocity may change from the server's, in metres per second
		// squared over the time since the last claim: the force the assembly may
		// have met, for its mass.
		float Acceleration = 250.0f;

		// How far claims may move an assembly from where the server has it, in
		// metres, and how fast that allowance comes back once used, in metres per
		// second. The second is all the speed a lying player can gain.
		//@{
		float Divergence = 5.0f;
		float DivergenceRate = 5.0f;
		//@}

		// How far two joined parts may have moved apart or together, in metres.
		float Stretch = 0.5f;

		// How many corrections lose the assembly. One is forgiven for every
		// `ForgiveTicks` ticks.
		//@{
		uint32_t Strikes = 8;
		uint32_t ForgiveTicks = 30;
		//@}
	};

	// What one `Check` did, in assemblies.
	//
	// @since v0.27
	struct OwnedStateResult {
		// Claims that stood.
		size_t Accepted = 0;
		// Claims put back.
		size_t Corrected = 0;
		// Assemblies that went back to the server: too many corrections, or a
		// vehicle whose owner is not the player driving it.
		size_t Revoked = 0;
	};

	// Holds owned assemblies to `OwnedStateLimits` across ticks. One per world.
	//
	// @since v0.27
	class OwnedStateGuard {
	  public:
		explicit OwnedStateGuard(const OwnedStateLimits &limits = {}) : Limits(limits) {}

		// Takes vehicles from owners who no longer drive them, and remembers where
		// the server has every owned part. Call right before applying claims.
		//
		// @return How many assemblies were taken back.
		size_t Begin(ecs::Store &store);

		// Judges what was applied since `Begin` and puts back what may not stand.
		OwnedStateResult Check(ecs::Store &store);

	  private:
		struct Held {
			ecs::Entity Part;
			scene::Transform Placed;
			scene::Motion Moving;
			bool Moves = false;
		};
		struct Assembly {
			scene::OwnedAssembly Owned;
			// Its range of `Before`.
			size_t First = 0;
		};
		// What is remembered of an assembly between ticks, by its first part.
		struct Record {
			ecs::Entity Lead;
			ecs::Entity Player;
			uint64_t ClaimedTick = 0;
			uint64_t StruckTick = 0;
			uint32_t Strikes = 0;
			// What is left of `OwnedStateLimits::Divergence`, in metres.
			float Slack = 0.0f;
		};

		// How far the claim moves the assembly, in metres, or less than zero when
		// it may not stand.
		float Judge(const ecs::Store &store, const Assembly &assembly, float seconds, float slack) const;

		OwnedStateLimits Limits;
		std::vector<Assembly> Assemblies;
		std::vector<Held> Before;
		std::vector<Record> Records;
	};
}
