// What of a list made again as a whole has to go to the device.

#include "resources/SentBytes.hpp"

#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <vector>

TEST_SUITE_ID("engine.render.sentbytes")

using engine::render::SentBytes;

TEST_CASE("only the blocks that differ from what was sent are found", "[render][sentbytes]") {
	constexpr size_t BLOCK = SentBytes::BLOCK;
	SentBytes sent;
	std::vector<std::byte> now(BLOCK * 10 + 100);
	const auto change = [&] {
		const auto found = sent.Change(now);
		return std::vector<SentBytes::Range>(found.begin(), found.end());
	};
	using Ranges = std::vector<SentBytes::Range>;
	const Ranges whole{{0, uint32_t(now.size())}};
	CHECK(change() == whole);
	CHECK(change().empty());

	// Two far apart go by themselves, the short block at the end too.
	now[BLOCK * 2 + 5] = now.back() = std::byte{1};
	CHECK(change() == Ranges{{BLOCK * 2, BLOCK}, {BLOCK * 10, 100}});
	CHECK(change().empty());
	// Two with one block between them go as one.
	now[BLOCK] = now[BLOCK * 3] = std::byte{2};
	CHECK(change() == Ranges{{BLOCK, BLOCK * 3}});

	// Shorter is nothing new but for a last block cut off, and longer is only what came along.
	now.resize(BLOCK * 6);
	CHECK(change().empty());
	now.resize(BLOCK * 7);
	CHECK(change() == Ranges{{BLOCK * 6, BLOCK}});

	sent.Forget();
	CHECK(change() == Ranges{{0, uint32_t(now.size())}});
	now.clear();
	CHECK(change().empty());
}
