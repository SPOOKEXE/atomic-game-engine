// `update_counts` over the real profiler. What the figures mean is
// `engine.core.deltaprofile`'s to check; this is what an answer holds, what is refused
// and whose switch it is.

#include <engine/control/features/UpdateCounts.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.control.updatecounts")
TEST_DEPENDS("engine.core.deltaprofile")

using nlohmann::json;
using namespace engine;
using core::DeltaProfile;

namespace {
	// The profiler as a host would switch it, off again after the test.
	struct UpdateBench {
		int Asked = 0;
		control::Tool Tool = control::UpdateCountsTool({.Unit = "tick", .Collect = [this] {
															Asked++;
															DeltaProfile::SetEnabled(true);
														}});

		UpdateBench() {
			DeltaProfile::SetEnabled(false);
		}
		~UpdateBench() {
			DeltaProfile::SetEnabled(false);
		}
		UpdateBench(const UpdateBench &) = delete;
		UpdateBench &operator=(const UpdateBench &) = delete;

		json Call(const json &arguments) {
			std::string failure;
			json reply = Tool.Call(arguments, failure);
			INFO(failure);
			REQUIRE(failure.empty());
			return reply;
		}
	};
}

TEST_CASE("update_counts starts collection, ranks the places and resets on request", "[control][updates]") {
	UpdateBench bench;
	json reply = bench.Call(json::object());
	CHECK(bench.Asked == 1);
	CHECK(reply["collection_started_now"] == true);
	CHECK(reply["closed_frames"] == 0);
	CHECK(reply["places"].empty());

	for (int tick = 0; tick < 200; tick++) {
		ENGINE_DELTA_ROWS("controltest.busy", 500, 500);
		ENGINE_DELTA_ROWS("controltest.unchanged", tick == 199 ? 7 : 5, 0);
		ENGINE_DELTA("controltest.always");
		DeltaProfile::EndFrame();
	}
	reply = bench.Call({{"statistic", "max"}, {"limit", 2}});
	CHECK(reply["collection_started_now"] == false);
	CHECK(reply["unit"] == "tick");
	CHECK(reply["statistic"] == "max");
	CHECK(reply["closed_frames"] == 200);
	CHECK(reply["suspects"] == 2);
	CHECK(reply["left_out"] == 1);
	CHECK(reply["verdicts"].size() == 2);
	REQUIRE(reply["places"].size() == 2);
	const json first = reply["places"][0];
	CHECK(first["name"] == "controltest.unchanged");
	CHECK(first["verdict"] == "unchanged");
	CHECK(first["shown"] == json{{"hits", 1}, {"visited", 7}, {"changed", 0}});
	CHECK(first["total"] == json{{"hits", 200}, {"visited", 1002}, {"changed", 0}});
	CHECK(first["streak"] == 200);
	CHECK(reply["places"][1]["verdict"] == "always");
	CHECK(reply["places"][1]["total"]["visited"].is_null());

	reply = bench.Call({{"only_suspects", true}, {"reset", true}});
	CHECK(reply["places"].size() == 2);
	CHECK(reply["left_out"] == 0);
	CHECK(bench.Call(json::object())["closed_frames"] == 0);

	// A refused call starts nothing.
	const int asked = bench.Asked;
	for (const json &wrong :
		 {json{{"statistic", "mean"}}, json{{"limit", 0}}, json{{"reset", 1}}, json{{"wrong", true}}}) {
		std::string failure;
		CHECK(bench.Tool.Call(wrong, failure).is_null());
		CHECK_FALSE(failure.empty());
	}
	CHECK(bench.Asked == asked);
}
