#pragma once

// Where the rivers of a round body come to the level of a sea or a lake or run out of one, and what they do
// to it there.
//
// Upstream of such a place the river has its own surface, and downstream the still water fills its bed.
// So that nobody can tell which of the two is under them, the waves of the still water die down
// toward it, and from there on the water is the river's: with its colour, its earth and its current. It
// leaves the coast as a plume, which gets wider and thinner, leans the way the turning ball bends it and
// keeps off the land.
//
// All of it is one course of a few points for each mouth. `RoundWater` asks it for what floats, and
// `water-mouth.glsl` for each pixel: `MouthWaterOf` is the twin of `WaterMouthAt` there.
//
// @tier L9 · shared

#include <engine/core/types/Vector3.hpp>
#include <engine/parallel/Tasks.hpp>
#include <engine/scene/planets/PlanetGround.hpp>
#include <engine/scene/planets/Planets.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

namespace engine::water {
	// One place where a river comes to still water or runs out of a lake.
	struct RiverMouth {
		// The place where the river is as low as the still water.
		scene::PlanetPlace Way{0.0, 1.0, 0.0};
		// What its X and Z go along there. The river comes along X, or runs out of a lake against it.
		//@{
		scene::PlanetPlace AxisX{1.0, 0.0, 0.0}, AxisZ{0.0, 0.0, 1.0};
		//@}
		// Of the still water, in metres over the zero height, and whether that is the sea.
		double Level = 0.0;
		bool Sea = true;
		// Of the river. Its speed is below zero where it runs out of a lake.
		//@{
		float Width = 0.0f, Speed = 0.0f;
		// `RiverSiltOf`.
		float Silt = 0.0f;
		// How white it comes down there, `RapidsOf`.
		float Rapids = 0.0f;
		//@}
		// Metres down a river that runs out of a lake in which it takes over from that. 0 for others.
		float Leaves = 0.0f;
		// How much that one falls a metre there.
		float Falls = 0.0f;
		// Metres that its plume goes out from the coast.
		float Plume = 0.0f;
		// 0 to 1, so that no two plumes are torn the same way.
		float Luck = 0.0f;
		// Metres along the ground from which on nothing is known of it.
		float Reach = 0.0f;
		// The river of `scene::PlanetRivers`, and how far down that the place is, 0 to 1.
		//@{
		uint32_t Node = 0;
		double Share = 0.0;
		//@}
	};

	// Where the water of a river goes round its mouth, over X and Z of `RiverMouth` in metres.
	struct MouthCourse {
		static constexpr size_t POINTS = 8;
		// Of `Points`: where the level is that of the still water, and where the land ends.
		static constexpr size_t CROSSING = 2, COAST = 4;
		// One point of the course, in the middle of the river's water.
		struct Point {
			float X = 0.0f, Z = 0.0f;
			// Metres aside to which there is water of the river. All is up to 0.45 of that.
			float Half = 1.0f;
			// How much of the water there is the river's.
			float Own = 0.0f;
		};
		std::array<Point, POINTS> Points{};
		// Metres from the crossing at which the waves of the still water are whole.
		float Calms = 1.0f;
	};

	// The still water at a place near mouths.
	struct MouthWater {
		// How much of it came down a river, 0 to 1, and how much earth that carries.
		float Own = 0.0f, Silt = 0.0f;
		// The share of their height its waves have.
		float Waves = 1.0f;
		// Metres a second over X and Z.
		float FlowX = 0.0f, FlowZ = 0.0f;
		// How far the current is that and no longer the river's own, 0 at the crossing and 1 from the
		// coast on.
		float Out = 1.0f;
	};
	// @param x, z    Metres from the mouth, over its axes.
	// @param seconds Of the clock of the water, for the slow stirs that tear a plume at its sides, or
	//                nothing for its mean.
	[[nodiscard]] MouthWater MouthWaterOf(
		const RiverMouth &mouth, const MouthCourse &course, float x, float z, std::optional<float> seconds
	);

	// See the top of the file.
	class RoundMouths {
	  public:
		// Those of a land, or null where no river ends. Whoever asks again while somebody holds them
		// gets the same ones.
		//
		// @param radius Metres of the ball.
		// @param sea    Metres of its sea over the zero height. Lakes alone count without one.
		// @threadsafe
		[[nodiscard]] static std::shared_ptr<const RoundMouths>
		Of(const std::shared_ptr<const scene::PlanetGround> &land, double radius, bool hasSea, double sea);

		std::span<const RiverMouth> All() const {
			return Mouths;
		}
		// `RiverMouth::Way` of each, close together for who has to look at thousands of them in a frame.
		std::span<const std::array<float, 3>> Ways() const {
			return Places;
		}
		// Asks the ground the first time, some hundred times.
		// @threadsafe
		[[nodiscard]] const MouthCourse &CourseOf(size_t mouth) const;
		// The same for a picture, which does not wait: null until a worker has asked the ground.
		// One thread at a time calls it.
		[[nodiscard]] const MouthCourse *CourseSoon(size_t mouth) const;
		// Whether a worker is still at one of those.
		bool Arriving() const {
			return Laying.Outstanding() > 0;
		}
		// The largest `RiverMouth::Reach`.
		double Furthest() const {
			return 0.5 * Box * Radius;
		}

		// The still water at a place, `level` metres over the zero height, with its flow in the axes of
		// the ball.
		//
		// @param seconds As in `MouthWaterOf`.
		// @threadsafe
		struct Still {
			float Own = 0.0f, Silt = 0.0f, Waves = 1.0f, Out = 1.0f;
			// Whether any mouth is so near that it was asked.
			bool Near = false;
			core::Vector3 Flow;
		};
		[[nodiscard]] Still
		At(const scene::PlanetPlace &way, double level, std::optional<float> seconds = std::nullopt) const;

	  private:
		struct Course {
			std::once_flag Once;
			std::atomic<bool> Ready{false};
			// Whether a worker was asked.
			bool Asked = false;
			MouthCourse Made;
		};
		std::array<int32_t, 3> BoxOf(const scene::PlanetPlace &way) const;
		MouthCourse Lay(const RiverMouth &mouth) const;

		std::shared_ptr<const scene::PlanetGround> Land;
		double Radius = 1.0;
		std::vector<RiverMouth> Mouths;
		std::vector<std::array<float, 3>> Places;
		mutable std::vector<Course> Courses;
		// By boxes of space so wide that a mouth is in eight at most: which ones reach into each.
		//@{
		struct Boxed {
			std::array<int32_t, 3> Box;
			uint32_t Mouth;
			auto operator<=>(const Boxed &) const = default;
		};
		double Box = 1.0;
		std::vector<Boxed> Near;
		//@}
		// The last, for its tasks use the rest.
		mutable parallel::TaskScope Laying{
			"mouths of rivers", parallel::TaskLane::Background, core::ProfileCategory::Terrain
		};
	};
}
