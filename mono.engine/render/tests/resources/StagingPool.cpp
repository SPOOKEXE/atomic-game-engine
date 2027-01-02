// `StagingPool`: an upload buffer set aside goes to a later upload it is large
// enough for, never while the card may read it, and none is kept for ever.

#include "resources/StagingPool.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <vector>

TEST_SUITE_ID("engine.render.stagingpool")

namespace {
	using namespace engine::render;

	// Never looked into, only told apart.
	SDL_GPUTransferBuffer *Handle(uintptr_t number) {
		return reinterpret_cast<SDL_GPUTransferBuffer *>(number * 64);
	}
}

TEST_CASE("an upload buffer set aside serves a later upload that fits in it, once", "[render][memory]") {
	StagingPool pool;
	std::vector<SDL_GPUTransferBuffer *> drop;
	const auto frames = [&](uint64_t count) {
		for (uint64_t frame = 0; frame < count; frame++)
			pool.NextFrame(drop);
	};
	pool.Park({Handle(1), 800'000}, drop);
	pool.Park({Handle(2), 500'000}, drop);
	frames(StagingPool::QUIET_FRAMES - 1);
	// The card may still read them.
	CHECK(pool.Take(400'000).Handle == nullptr);
	pool.Park({Handle(3), 400'000}, drop);
	pool.NextFrame(drop);

	// The smallest that is old enough, and none that would be mostly empty.
	const StagingPool::Buffer taken = pool.Take(400'000);
	CHECK(taken.Handle == Handle(2));
	CHECK(taken.Capacity == 500'000);
	CHECK(pool.Take(300'000).Handle == nullptr);
	CHECK(pool.Take(800'001).Handle == nullptr);
	CHECK(pool.Take(800'000).Handle == Handle(1));
	CHECK(pool.Take(800'000).Handle == nullptr);
	CHECK(pool.Bytes() == 400'000);
	CHECK(drop.empty());

	// A small one serves the smallest of uploads.
	pool.Park({Handle(4), 64 << 10}, drop);
	frames(StagingPool::QUIET_FRAMES);
	CHECK(pool.Take(4).Handle == Handle(4));
}

TEST_CASE("upload buffers set aside have a limit of bytes and of frames", "[render][memory]") {
	StagingPool pool;
	std::vector<SDL_GPUTransferBuffer *> drop;
	pool.Park({Handle(1), StagingPool::MOST_EACH + 1}, drop);
	CHECK(drop == std::vector{Handle(1)});
	CHECK(pool.Count() == 0);

	drop.clear();
	constexpr size_t ROOM = StagingPool::MOST_BYTES / StagingPool::MOST_EACH;
	for (size_t index = 0; index < ROOM + 2; index++)
		pool.Park({Handle(10 + index), StagingPool::MOST_EACH}, drop);
	CHECK(drop == std::vector{Handle(10), Handle(11)});
	CHECK(pool.Bytes() == StagingPool::MOST_BYTES);

	drop.clear();
	for (uint64_t frame = 0; frame < StagingPool::MOST_FRAMES; frame++)
		pool.NextFrame(drop);
	CHECK(drop.empty());
	pool.Park({Handle(9), 100}, drop);
	drop.clear();
	pool.NextFrame(drop);
	CHECK(drop.size() == ROOM - 1);
	CHECK(pool.Count() == 1);
	pool.Clear(drop);
	CHECK(pool.Count() == 0);
	CHECK(pool.Bytes() == 0);
}
