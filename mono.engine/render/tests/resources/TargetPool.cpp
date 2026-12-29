// `TargetPool`: a render target set aside goes to the next frame's request for
// the same shape, to one of them only, and none is kept for ever.

#include "resources/TargetPool.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <set>
#include <vector>

TEST_SUITE_ID("engine.render.targetpool")

namespace {
	using namespace engine::render;

	// Never looked into, only told apart.
	SDL_GPUTexture *Texture(uintptr_t number) {
		return reinterpret_cast<SDL_GPUTexture *>(number * 64);
	}

	TargetShape Shape(uint32_t width, uint32_t height) {
		SDL_GPUTextureCreateInfo info{};
		info.format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
		info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
		info.width = width;
		info.height = height;
		info.layer_count_or_depth = 1;
		info.num_levels = 1;
		return ShapeOf(info);
	}
}

TEST_CASE("a target set aside serves the next frame's request for its shape, once", "[render][memory]") {
	TargetPool pool;
	std::vector<SDL_GPUTexture *> drop;
	pool.Park(Texture(1), Shape(640, 480), 100, drop);
	// What was recorded this frame may still name it.
	CHECK(pool.Take(Shape(640, 480)) == nullptr);
	pool.NextFrame(drop);
	CHECK(pool.Take(Shape(640, 481)) == nullptr);
	TargetShape other = Shape(640, 480);
	other.Usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
	CHECK(pool.Take(other) == nullptr);
	CHECK(pool.Take(Shape(640, 480)) == Texture(1));
	CHECK(pool.Take(Shape(640, 480)) == nullptr);
	CHECK(pool.Bytes() == 0);
	CHECK(drop.empty());

	// A texture with properties of its own stands in for no other.
	SDL_GPUTextureCreateInfo made{};
	made.width = made.height = 4;
	made.props = 1;
	CHECK_FALSE(ShapeOf(made).IsValid());
	pool.Park(Texture(2), ShapeOf(made), 100, drop);
	CHECK(drop == std::vector{Texture(2)});
}

TEST_CASE("two views of different sizes drawn in turn stop making targets", "[render][memory]") {
	// One owner with room for one size, as the depth pyramid has, asked by both views
	// each frame and by one a frame.
	for (const bool together : {true, false}) {
		TargetPool pool;
		std::vector<SDL_GPUTexture *> drop;
		std::set<SDL_GPUTexture *> all;
		SDL_GPUTexture *held = nullptr;
		TargetShape holds;
		uintptr_t next = 1;
		size_t madeLate = 0;
		for (int frame = 0; frame < 40; ++frame) {
			pool.NextFrame(drop);
			for (int view = 0; view < 2; ++view) {
				if (!together && frame % 2 != view) continue;
				const TargetShape wanted = view == 0 ? Shape(640, 480) : Shape(320, 700);
				if (holds == wanted) continue;
				pool.Park(held, holds, 100, drop);
				held = pool.Take(wanted);
				if (held == nullptr) {
					held = Texture(next++);
					REQUIRE(all.insert(held).second);
					madeLate += frame >= 4;
				}
				holds = wanted;
			}
		}
		CHECK(madeLate == 0);
		CHECK(drop.empty());
	}
}

TEST_CASE("the pool is bounded in bytes and in frames", "[render][memory]") {
	constexpr uint64_t PIECE = TargetPool::MOST_BYTES / 4;
	TargetPool pool;
	std::vector<SDL_GPUTexture *> drop;
	// A view dragged to a new size each frame gives up a set nobody asks for again.
	for (uint32_t step = 0; step < 32; ++step) {
		pool.NextFrame(drop);
		pool.Park(Texture(step + 1), Shape(100 + step, 100), PIECE, drop);
		REQUIRE(pool.Bytes() <= TargetPool::MOST_BYTES);
	}
	CHECK(pool.Count() == 4);
	REQUIRE(drop.size() == 28);
	CHECK(drop.front() == Texture(1));
	// One larger than all of it goes, and nothing goes for it.
	pool.Park(Texture(99), Shape(9000, 9000), TargetPool::MOST_BYTES + 1, drop);
	CHECK(drop.back() == Texture(99));
	CHECK(pool.Count() == 4);

	// Nothing stays past its time.
	for (uint64_t frame = 0; frame <= TargetPool::MOST_FRAMES; ++frame)
		pool.NextFrame(drop);
	CHECK(pool.Count() == 0);
	CHECK(pool.Bytes() == 0);
	CHECK(std::set(drop.begin(), drop.end()).size() == drop.size());
	CHECK(drop.size() == 33);

	pool.Park(Texture(200), Shape(8, 8), 1, drop);
	pool.Clear(drop);
	CHECK(drop.back() == Texture(200));
	CHECK(pool.Count() == 0);
}
