// One worked case and one refusal per function. `engine.scripthost.math` runs
// the same functions against the Luau loops they stand in for, bit for bit.

#include <engine/core/math/Deform.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cstring>
#include <vector>

TEST_SUITE_ID("engine.core.math.deform")
TEST_TIER("fast")

namespace math = engine::core::math;
namespace deform = engine::core::math::deform;
using Catch::Approx;

namespace {
	template <typename T> math::Bytes Span(std::vector<T> &values) {
		return std::as_writable_bytes(std::span(values));
	}
}

TEST_CASE("links, clusters and bones", "[math][deform]") {
	// A link of rest 1 stretched to 3 between a pinned and a free particle.
	std::vector<double> positions{0, 0, 0, 3, 0, 0}, weights{0, 1};
	std::vector<std::byte> links(32);
	const uint32_t ends[2] = {0, 1};
	const double row[3] = {1, 0, 0};
	std::memcpy(links.data(), ends, 8);
	std::memcpy(links.data() + 8, row, 24);
	REQUIRE(deform::SolveLinks(Span(positions), Span(weights), links, 1, 1));
	CHECK(positions[0] == 0.0);
	CHECK(positions[3] == Approx(1.0));
	CHECK_FALSE(deform::SolveLinks(Span(positions), Span(weights), links, 2, 1));

	// Two free particles pulled all the way to their cluster's rest shape.
	std::vector<double> cluster{0, 0, 0, 4, 0, 0}, rest{-1, 0, 0, 1, 0, 0};
	std::vector<uint8_t> pinned{0, 0};
	std::vector<uint32_t> offsets{0, 2}, members{0, 1};
	REQUIRE(
		deform::ShapeMatch(Span(cluster), Span(pinned), Span(offsets), Span(members), Span(rest), 1, 1.0)
	);
	CHECK(cluster[0] == Approx(1.0));
	CHECK(cluster[3] == Approx(3.0));
	members[1] = 9;
	CHECK_FALSE(
		deform::ShapeMatch(Span(cluster), Span(pinned), Span(offsets), Span(members), Span(rest), 1, 1.0)
	);

	// An identity bone that stretches to twice its length.
	std::vector<double> out(3), vertex{0, 1, 0};
	std::vector<double> bones{0, 0, 0, 0, 1, 0, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0};
	std::vector<std::byte> influence(12);
	const double whole = 1;
	std::memcpy(influence.data() + 4, &whole, 8);
	std::vector<uint32_t> spans{0, 1};
	REQUIRE(
		deform::DualQuaternionSkin(Span(out), Span(vertex), Span(bones), 1, Span(spans), influence, 1, 1.0)
	);
	CHECK(out[1] == Approx(2.0));
	CHECK_FALSE(
		deform::DualQuaternionSkin(Span(out), Span(vertex), Span(bones), 2, Span(spans), influence, 1, 1.0)
	);
}

TEST_CASE("a buffer that is its own index list stays in bounds", "[math][deform]") {
	// The first link moves particle 1, whose x is where the second link's ends are.
	std::vector<double> shared(16, 0.0);
	const uint32_t ends[2] = {0, 1};
	const double far = 1e300;
	std::vector<double> weights(5, 1.0);
	for (size_t link = 0; link < 2; ++link)
		std::memcpy(shared.data() + link * 4, ends, 8);
	shared[5] = far;
	CHECK(deform::SolveLinks(Span(shared), Span(weights), Span(shared), 2, 2));
	CHECK_FALSE(deform::SolveLinks(Span(shared), Span(weights), {}, 0, UINT32_MAX));
}
