#pragma once

// Where plants were trodden down, and by whom they are right now.
//
// A world whose plants have a `TrailSeconds` remembers the ways characters, moving parts and
// scripts went over its ground: short strips of ground with the time each was pressed. What
// draws plants works out from the clock how far each has risen again, so a trail that stands
// costs no work. Places are kept from the world's own zero, so moving its origin moves
// nothing here.
//
// It is each machine's own and only of plants: nothing collides with it, and it is neither
// saved nor sent. What scripts press on a server goes out as `TrampleCalls`.
//
// @tier L7 · shared
// @since v0.28

#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The longest a trail may be asked to last, in seconds.
	inline constexpr float MAXIMUM_TRAIL_SECONDS = 3600.0f;
	// How many times longer a way stands that is walked again and again.
	inline constexpr float TRAMPLE_WORN = 3.0f;
	// The share of its time a trail stands before it starts to rise.
	inline constexpr float TRAMPLE_STANDS = 0.35f;
	// The strips one world remembers. The oldest make room.
	inline constexpr size_t MAXIMUM_TRAMPLE_STAMPS = 8192;
	// Metres past a body's side at which nothing is brushed any more.
	inline constexpr float TRAMPLE_BRUSH = 0.55f;
	// The widest a script may press at once.
	inline constexpr float MAXIMUM_TRAMPLE_RADIUS = 32.0f;
	// Script presses a client is told of, the last ones.
	inline constexpr size_t MAXIMUM_TRAMPLE_CALLS = 32;
	// Moving things besides characters that press plants, the nearest and largest first, and
	// how far from a viewer.
	//@{
	inline constexpr size_t MAXIMUM_TRAMPLE_BODIES = 32;
	inline constexpr float TRAMPLE_BODY_REACH = 60.0f;
	//@}

	struct TrampleStamp;

	// The frame a piece of ground is told in, where its up is +Y. In a flat world it is the
	// world's own, and nothing is turned.
	struct TrampleChart {
		core::Vector3 X{1.0f, 0.0f, 0.0f}, Up = core::Vector3::YAxis, Z{0.0f, 0.0f, 1.0f};

		static TrampleChart Of(const core::Vector3 &up);
		bool Flat() const {
			return Up == core::Vector3::YAxis;
		}
		// The world's numbers as the chart has them.
		//@{
		core::Vector3 Into(const core::Vector3 &world) const;
		std::array<double, 3> Into(const std::array<double, 3> &world) const;
		TrampleStamp Into(const TrampleStamp &stamp) const;
		//@}
		bool operator==(const TrampleChart &) const = default;
	};

	// The ground somebody stands over: a strip with round ends.
	struct TrampleTread {
		ecs::Entity Source;
		// Under its middle, at the height of its lowest point.
		core::Vector3 Feet;
		// Level, from there to the middle of one round end. Zero is a disc.
		core::Vector3 Axis;
		// Half its width, and how tall it is.
		float Side = 0.0f;
		float Tall = 0.0f;
		// Whether it is a character and not a thing.
		bool Walks = false;
	};

	// One strip of ground somebody went over, or a disc a script pressed.
	struct TrampleStamp {
		// Metres from the world's zero.
		std::array<double, 3> From{};
		// To where it went. Zero is a disc.
		core::Vector3 Way;
		// `TrampleTread::Axis`, level.
		core::Vector3 Axis;
		float Side = 0.0f;
		// 0 to 1.
		float Strength = 1.0f;
		// The world's time it was pressed at.
		double Seconds = 0.0;
	};

	// What a stamp does to one place.
	struct TramplePress {
		// Which way plants lie, and how far over, 0 to 1.
		float PushX = 0.0f, PushZ = 0.0f;
		// How flat they are pressed besides, 0 to 1.
		float Crush = 0.0f;
		// How hard it was in all, 0 to 1. Zero did nothing.
		float Strength = 0.0f;
		// Metres above `TrampleStamp::From` the ground was pressed at.
		float Rise = 0.0f;
		// Whether it is behind where the strip starts, which is the strip before's to press.
		bool Behind = false;
	};

	// @param stamp As the chart of its ground has it.
	// @param x     Metres from `TrampleStamp::From`, and so is `z`.
	TramplePress TramplePressOf(const TrampleStamp &stamp, float x, float z);

	// How much of a press is left: 1 while it stands, 0 once it is gone.
	//
	// @param seconds The plant's trail time.
	// @param worn How often the place was walked again, 0 to 1.
	float TrampleLeft(float age, float seconds, float worn);

	// The ways of one world, the newest last. Copied to whoever draws them.
	struct TrampleTrail {
		// By number, see `At`.
		std::vector<TrampleStamp> Ring;
		// The number of the oldest that is kept and of the next to come. A number is never used
		// again.
		uint64_t First = 0, Next = 0;
		// The store it is of.
		uint64_t World = 0;
		// The world's time.
		double Seconds = 0.0;
		// The longest trail time of its plants. Zero remembers nothing.
		float Longest = 0.0f;

		const TrampleStamp &At(uint64_t number) const {
			return Ring[number % MAXIMUM_TRAMPLE_STAMPS];
		}
		void Press(const TrampleStamp &stamp);
		void Forget() {
			First = Next;
		}
		// Becomes a copy of another by taking what is new in it.
		void Follow(const TrampleTrail &other);
		// Whether a stamp was pressed between these ages.
		bool Any(double youngest, double oldest) const;
	};

	// Resource: the trail of this world as its machine saw it made. Local.
	struct TrampleMemory {
		// Somebody on their way.
		struct Walker {
			ecs::Entity Source;
			// Where the strip under way starts, and where they were last.
			std::array<double, 3> From{}, At{};
			core::Vector3 Axis;
			float Side = 0.0f;
			float Strength = 1.0f;
			// Since when they stand still.
			double Rests = 0.0;
			bool Here = false;
		};
		// A thing made of parts that moved near a viewer. It presses plants while it lies there,
		// too.
		struct Body {
			ecs::Entity Source;
			std::vector<ecs::Entity> Parts;
		};

		TrampleTrail Trail;
		std::vector<Walker> Walkers;
		std::vector<Body> Bodies;
		// The next of `TrampleCalls` to press.
		uint64_t Heard = 0;
	};

	// One press of a script.
	struct TrampleCall {
		// Metres from the world's zero.
		std::array<double, 3> At{};
		float Radius = 0.0f;
		float Strength = 1.0f;
		// The authority's tick.
		uint64_t Tick = 0;
	};

	// Resource: the last places scripts of the authority pressed, for its clients. Replicated.
	struct TrampleCalls {
		std::array<TrampleCall, MAXIMUM_TRAMPLE_CALLS> Ring{};
		// How many there were.
		uint64_t Next = 0;
		// Seconds of one of its ticks.
		double Step = 0.0;
	};

	// Lists who stands on the ground: every character, and with a trail in the world the moving
	// things `StepTrample` found.
	void CollectTrampleTreads(ecs::Store &store, std::vector<TrampleTread> &treads);

	// Follows everybody for one tick and remembers where they went.
	//
	// @param longest The longest trail time of the world's plants that `FoliageSpecies` do not
	//                say themselves.
	void StepTrample(ecs::Store &store, float longest = 0.0f);

	// Presses plants down in a disc, on this machine, and on an authority for its clients too.
	//
	// @param position Relative to the world's origin.
	// @param strength 0 to 1.
	void PressTrample(ecs::Store &store, const core::Vector3 &position, float radius, float strength);

	// How trodden a place is now, 0 to 1. Plants that rise sooner than the world's slowest are
	// less so.
	float TrampleAt(const ecs::Store &store, const core::Vector3 &position);

	// Registers the two resources. Called by `RegisterSceneComponents`.
	void RegisterTrampleComponents();
}
