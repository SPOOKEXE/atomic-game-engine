#pragma once

// Places where time runs slower, faster or not at all.
//
// A `TimeVolume` is a ball, a box, a cone or the whole world with a rate of its own. A thing
// at rate r steps by r times the step. Everything that moves asks one question, "how fast
// does time run here?", and `TimeField` is the one answer: at most eight volumes, collected
// once a tick for what decides, and once a picture for what is only seen.
//
// `time-field.glsl` holds the same arithmetic for the card. Change both or neither; a test
// compares them.
//
// A world without a volume has no field, and nobody pays for the question.
//
// @tier L7 · shared

#include <engine/core/types/CFrame.hpp>
#include <engine/core/types/Vector3.hpp>
#include <engine/ecs/Entity.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace engine::ecs {
	class Store;
}

namespace engine::scene {
	// The most volumes that count at once. Past that the lowest priorities are left out.
	inline constexpr size_t MAXIMUM_TIME_VOLUMES = 8;
	inline constexpr float MAXIMUM_TIME_RATE = 4.0f;
	// Under this a body stands still: what is left would take minutes to show, and a body at
	// rate r weighs 1/r to what it touches.
	inline constexpr float STILL_TIME_RATE = 1.0f / 64.0f;

	enum class TimeVolumeShape : uint8_t {
		Ball,
		Box,
		// From its place along its look, as a lamp shines.
		Cone,
		// The whole world, whatever the other sizes say.
		Everywhere,
	};

	// On a `TimeVolume`.
	struct TimeVolume {
		// Where it is on the part or attachment it is under, or in the world under anything else.
		core::CFrame Frame;
		// Edge lengths of a box, in metres.
		core::Vector3 Size{10.0f, 10.0f, 10.0f};
		// Of a ball, in metres.
		float Radius = 5.0f;
		// Of a cone, in metres, and its whole angle in degrees.
		//@{
		float Length = 20.0f;
		float Angle = 45.0f;
		//@}
		// Own seconds in one second of the world.
		float Rate = 0.25f;
		// How far inside its edge the full rate is reached, in metres. Nothing outside is touched.
		float Feather = 0.5f;
		// A higher one has the last word where two overlap.
		int32_t Priority = 0;
		TimeVolumeShape Shape = TimeVolumeShape::Ball;
		bool Enabled = true;
		// Whether a thing keeps its momentum when its rate rises. Off, it leaves no faster than
		// it was seen to move.
		bool KeepsPush = true;
		// Explicit padding.
		std::array<uint8_t, 5> Reserved{};
	};

	// On a `TimeVolume` that is on: what its own clock showed when its rate last changed. It
	// starts with the clock that runs beneath it at its place, each time it is turned on.
	// Written by the authority and sent, so that a machine that joins late reads the same clock.
	struct TimeVolumeClock {
		// The volume's own clock at that moment.
		double Seconds = 0.0;
		// That moment on the clock of the world, as `WorldSeconds` tells it.
		double At = 0.0;
		// The rate since then.
		float Rate = 1.0f;
		// Explicit padding.
		float Reserved = 0.0f;
	};

	// On a `LocalTime`: a rate for the thing it is under, whatever the place.
	struct LocalTime {
		// Times the rate of the place.
		float Scale = 1.0f;
		bool Enabled = true;
		// Off, no `TimeVolume` reaches it: for the one who holds the light.
		bool Volumes = true;
		// Explicit padding.
		std::array<uint8_t, 2> Reserved{};
	};

	// One volume, ready to be asked. Everything in it is finite.
	struct TimeFieldVolume {
		core::CFrame Frame;
		// Ball: the radius in X. Box: half its edges. Cone: the sine and cosine of half its
		// angle, and its length.
		core::Vector3 Size;
		float Rate = 1.0f;
		float Feather = 0.0f;
		TimeVolumeShape Shape = TimeVolumeShape::Ball;
		bool KeepsPush = true;
		// What its clock shows less what the clock of the world shows, in seconds.
		double ClockLag = 0.0;
		ecs::Entity Source;
	};

	// Where a place lies to the edge of a volume.
	struct TimeVolumeEdge {
		// Metres to the edge, below zero inside. No edge is nearer than that.
		float Distance = 0.0f;
		// The way in which that grows fastest, in the world, or zero where there is none.
		core::Vector3 Away;
	};

	// Resource: the volumes of this tick, the lowest priority first. Derived on each machine
	// by `SyncTimeField`, never saved and never sent.
	struct TimeField {
		std::array<TimeFieldVolume, MAXIMUM_TIME_VOLUMES> Volumes;
		size_t Count = 0;

		bool Empty() const {
			return Count == 0;
		}

		// How much of a volume a place has, 0 outside it to 1.
		float WeightAt(size_t volume, const core::Vector3 &place) const;

		// How far a place is from the edge of a volume, for what has to change more slowly over
		// the ground than `WeightAt` does, as waves must. `Everywhere` has no edge.
		TimeVolumeEdge EdgeAt(size_t volume, const core::Vector3 &place) const;

		// Own seconds in one second of the world at a place, 0 to 4. Each volume pulls the
		// rate towards its own by its weight there.
		float RateAt(const core::Vector3 &place) const;

		// A rate no place in a ball falls under, at most 1. For who counts how long something
		// lasts without knowing where in the ball it is.
		float LeastRateIn(const core::Vector3 &centre, float radius) const;
	};

	// What the nearest `LocalTime` above a thing asks for.
	struct LocalTimeScale {
		float Scale = 1.0f;
		bool Volumes = true;

		// The rate of a thing at a place.
		float RateAt(const TimeField &field, const core::Vector3 &place) const;
	};

	// Seconds on the clock of the world: the authority's ticks, which a replica carries on by
	// its own clock between messages.
	double WorldSeconds(const ecs::Store &store);

	// Brings the clocks of the volumes and the resource up to date. Runs once a tick as
	// `scene.time-field`, before gravity. A client calls it before it predicts.
	void SyncTimeField(ecs::Store &store);

	// The field of this tick, or null where there is none and every rate is 1.
	const TimeField *TimeFieldOf(const ecs::Store &store);

	// The field as it is in this picture, each volume on its carrier's drawn frame.
	TimeField DrawnTimeField(const ecs::Store &store);

	// The rate at a place now, a change made since the last tick included.
	float TimeRateAt(const ecs::Store &store, const core::Vector3 &place);

	// What the nearest `LocalTime` on or above `thing` asks for. One lookup in a world
	// without any.
	LocalTimeScale LocalTimeOf(const ecs::Store &store, ecs::Entity thing);

	// The components and the classes. Called by the scene's own registration.
	//@{
	void RegisterTimeVolumeComponents();
	void RegisterTimeVolumeClasses();
	//@}
}
