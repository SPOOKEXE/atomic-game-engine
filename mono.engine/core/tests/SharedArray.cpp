// Copies of an array share it until one is written, also from several threads.

#include <engine/core/SharedArray.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <numeric>
#include <thread>
#include <vector>

TEST_SUITE_ID("engine.core.sharedarray")
TEST_TIER("fast")

using engine::core::SharedArray;

TEST_CASE("a shared array is written by one holder alone", "[sharedarray]") {
	SharedArray<int> empty;
	CHECK(empty.empty());
	CHECK(empty.begin() == empty.end());
	CHECK(empty == SharedArray<int>(std::vector<int>{}));

	std::vector<int> values{1, 2, 3};
	const int *const bytes = values.data();
	SharedArray<int> first(std::move(values));
	CHECK(first.data() == bytes);
	SharedArray<int> second = first;
	CHECK(second.SharesWith(first));
	CHECK(second.data() == bytes);

	second.Edit()[1] = 9;
	CHECK_FALSE(second.SharesWith(first));
	CHECK(first == std::vector<int>{1, 2, 3});
	CHECK(second == std::vector<int>{1, 9, 3});
	// Alone again, so a write stays where the values are.
	const int *const own = second.data();
	second.Edit()[1] = 2;
	CHECK(second.data() == own);
	CHECK(second == first);

	SharedArray<int> third = first;
	third.push_back(4);
	CHECK(first.size() == 3);
	CHECK(third == std::vector<int>{1, 2, 3, 4});
	third = first;
	third.clear();
	CHECK(third.empty());
	CHECK(first.size() == 3);

	// Taken from one that shares, the values are a copy, and else they are moved.
	third = first;
	CHECK(third.Take() == std::vector<int>{1, 2, 3});
	CHECK(third.empty());
	CHECK(first.data() == bytes);
	CHECK(first.Take().data() == bytes);
	CHECK(first.empty());
}

TEST_CASE("threads write arrays that started as one", "[sharedarray]") {
	std::vector<int> values(4096);
	std::iota(values.begin(), values.end(), 0);
	for (int round = 0; round < 50; ++round) {
		SharedArray<int> whole(values);
		std::vector<SharedArray<int>> copies(4, whole);
		whole.clear();
		std::vector<std::thread> writers;
		for (int at = 0; at < 4; ++at)
			writers.emplace_back([&mine = copies[static_cast<size_t>(at)], at] {
				for (int &value : mine.Edit())
					value += at;
			});
		for (std::thread &writer : writers)
			writer.join();
		for (int at = 0; at < 4; ++at) {
			const SharedArray<int> &mine = copies[static_cast<size_t>(at)];
			REQUIRE(mine.front() == at);
			REQUIRE(mine.back() == 4095 + at);
		}
	}
}
