// The tree gives the distances a walk over every box gives, to the bit.

#include <engine/parallel/Jobs.hpp>
#include <engine/scene/environment/ReceiverIndex.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.receiver-index")
TEST_TIER("fast")

using engine::core::AABB;
using engine::core::Vector3;
using engine::scene::ReceiverDistance;
using engine::scene::ReceiverFilter;
using engine::scene::ReceiverIndex;

namespace {
	struct ReceiverJobs {
		ReceiverJobs() {
			engine::parallel::Jobs::Start(4);
		}
		~ReceiverJobs() {
			engine::parallel::Jobs::Stop();
		}
	};

	ReceiverDistance WalkedDistance(const std::vector<AABB> &boxes, const Vector3 &place) {
		ReceiverDistance found;
		for (const AABB &box : boxes) {
			const Vector3 near = place - box.ClosestPoint(place);
			const Vector3 centre = place - box.Centre();
			found.NearestSquared = std::min(found.NearestSquared, near.Dot(near));
			found.CentreSquared = std::min(found.CentreSquared, centre.Dot(centre));
		}
		return found;
	}

	// Counts what touches a slab of the world, and some rows wherever they are.
	struct SlabFilter final : ReceiverFilter {
		const std::vector<AABB> &Boxes;
		const std::vector<uint32_t> &Always;
		float Low, High;

		SlabFilter(const std::vector<AABB> &boxes, const std::vector<uint32_t> &always, float low, float high)
			: Boxes(boxes), Always(always), Low(low), High(high) {}

		bool MayCount(const AABB &box) const override {
			return box.Maximum.X >= Low && box.Minimum.X <= High;
		}
		bool Counts(uint32_t row) const override {
			return MayCount(Boxes[row]) || std::ranges::binary_search(Always, row);
		}
	};

	bool SameBits(const ReceiverDistance &one, const ReceiverDistance &other) {
		return std::bit_cast<uint32_t>(one.NearestSquared) == std::bit_cast<uint32_t>(other.NearestSquared) &&
			   std::bit_cast<uint32_t>(one.CentreSquared) == std::bit_cast<uint32_t>(other.CentreSquared);
	}
}

TEST_CASE("the nearest receivers of many places are those of a plain walk", "[scene][receiver-index]") {
	const ReceiverJobs jobs;
	std::mt19937 random(7);
	const auto between = [&random](float low, float high) {
		return std::uniform_real_distribution<float>(low, high)(random);
	};
	const auto somewhere = [&](float reach) {
		return Vector3{between(-reach, reach), between(-10.0f, 10.0f), between(-reach, reach)};
	};

	// One index throughout, so that each course also follows a larger or smaller one.
	ReceiverIndex index;
	std::vector<ReceiverDistance> answers;
	for (const size_t count :
		 {size_t{0}, size_t{1}, size_t{7}, size_t{3000}, size_t{9000}, size_t{260}, size_t{40}}) {
		CAPTURE(count);
		std::vector<AABB> boxes;
		for (size_t at = 0; at < count; at++) {
			const Vector3 low = somewhere(200.0f);
			const Vector3 size{between(0.0f, 9.0f), between(0.0f, 9.0f), between(0.0f, 9.0f)};
			boxes.push_back({low, low + size});
		}
		if (count > 100) {
			constexpr float NOTHING = std::numeric_limits<float>::quiet_NaN();
			constexpr float ENDLESS = std::numeric_limits<float>::infinity();
			// A floor under everything, the same box many times over, and boxes no tree can hold.
			boxes[3] = {{-300.0f, -20.0f, -300.0f}, {300.0f, -15.0f, 300.0f}};
			std::fill(boxes.begin() + 10, boxes.begin() + 30, boxes[10]);
			boxes[40] = {{NOTHING, 0.0f, 0.0f}, {1.0f, NOTHING, 1.0f}};
			boxes[41] = {{-1.0f, -ENDLESS, -1.0f}, {1.0f, ENDLESS, 1.0f}};
		}
		std::vector<Vector3> places;
		for (size_t at = 0; at < 800; at++)
			places.push_back(somewhere(260.0f));
		// Middles and corners, where two boxes are as near as each other.
		for (size_t at = 0; at < std::min<size_t>(count, 60); at++) {
			if (at == 40 || at == 41) continue;
			places.push_back(boxes[at].Centre());
			places.push_back(boxes[at].Maximum);
		}

		// For many places there is a tree, for one there is none.
		for (const size_t questions : {places.size(), size_t{1}}) {
			index.Build(boxes, questions);
			index.Nearest(places, answers);
			REQUIRE(answers.size() == places.size());
			size_t wrong = 0;
			for (size_t at = 0; at < places.size(); at++) {
				const ReceiverDistance walked = WalkedDistance(boxes, places[at]);
				wrong += SameBits(answers[at], walked) && SameBits(index.Nearest(places[at]), walked) ? 0 : 1;
			}
			CHECK(wrong == 0);

			// With a limit, what is within it is the same, and what is not is said to be over it.
			for (const float nearest : {-1.0f, 0.0f, 4.0f, 900.0f})
				for (const float centre : {-1.0f, 0.0f, 25.0f, std::numeric_limits<float>::infinity()})
					for (size_t at = 0; at < places.size(); at += 3) {
						const ReceiverDistance limit{nearest, centre};
						const ReceiverDistance walked = WalkedDistance(boxes, places[at]);
						const ReceiverDistance found = index.Nearest(places[at], nullptr, limit);
						const auto held = [](float one, float truth, float most) {
							return truth <= most ? one == truth : one > most;
						};
						wrong += held(found.NearestSquared, walked.NearestSquared, nearest) &&
										 held(found.CentreSquared, walked.CentreSquared, centre)
									 ? 0
									 : 1;
					}
			CHECK(wrong == 0);

			// Of the boxes in a wide, a narrow and an empty slab, with a few that always count.
			std::vector<uint32_t> always;
			for (size_t at = 5; at < count; at += 97)
				always.push_back(uint32_t(at));
			for (const std::vector<uint32_t> &apart : {always, std::vector<uint32_t>{}}) {
				index.Build(boxes, questions, apart);
				for (const auto &[low, high] :
					 {std::pair{-150.0f, 60.0f}, std::pair{10.0f, 11.0f}, std::pair{900.0f, 901.0f}}) {
					const SlabFilter filter(boxes, apart, low, high);
					std::vector<AABB> left;
					for (size_t at = 0; at < count; at++)
						if (filter.Counts(uint32_t(at))) left.push_back(boxes[at]);
					index.Nearest(places, answers, &filter);
					for (size_t at = 0; at < places.size(); at++)
						wrong += SameBits(answers[at], WalkedDistance(left, places[at])) ? 0 : 1;
				}
			}
			CHECK(wrong == 0);
		}
	}
}
