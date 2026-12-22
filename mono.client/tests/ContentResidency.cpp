// Which content a streamed world keeps, over time.

#include <engine/core/Name.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <client/ContentResidency.hpp>
#include <vector>

TEST_SUITE_ID("client.contentresidency")

using client::ContentResidency;
using engine::core::Name;

TEST_CASE("content goes once nothing has named it for a while", "[client][streaming]") {
	const Name rock("rock.amesh");
	const Name tree("tree.amesh");
	const Name sand("sand.atex");
	using Names = std::vector<Name>;
	ContentResidency held;
	Names gone;
	const auto release = [&](double now) {
		held.Release(now, 5.0, gone);
		return gone;
	};

	held.Want(Names{rock, sand, Name{}}, 0.0);
	held.Lease(Names{tree, rock}, 0.0);
	CHECK(held.Count() == 3);
	CHECK(release(100.0).empty());

	// Two reasons, and the last one to go is what starts the clock.
	held.Want(Names{sand}, 100.0);
	CHECK(release(200.0).empty());
	held.Lease(Names{}, 200.0);
	CHECK(release(204.0).empty());

	// Named again in time keeps it, and the wait starts over.
	held.Want(Names{sand, tree}, 204.0);
	CHECK(release(205.0) == Names{rock});
	held.Want(Names{}, 206.0);
	CHECK(release(210.0).empty());
	CHECK(release(211.0) == Names{sand, tree});
	CHECK(held.Count() == 0);
	CHECK(release(1000.0).empty());
}
