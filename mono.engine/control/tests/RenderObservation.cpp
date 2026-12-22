#include <engine/control/features/RenderObservation.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.control.renderobservation")

using namespace engine::control::features;
using nlohmann::json;

TEST_CASE("the render record tool checks its arguments and passes them on", "[control][hooks]") {
	RenderObservationRequest asked;
	size_t calls = 0;
	const auto tool = RenderObservationRecordsTool([&](const RenderObservationRequest &request) {
		asked = request;
		calls++;
		RenderObservationReply reply;
		reply.WasRecording = true;
		reply.Overwritten = 3;
		reply.NextAfter = 12;
		reply.More = true;
		reply.Records.push_back({{"hook", "render.frame"}});
		return reply;
	});
	CHECK(tool.Name == "render_observation_records");
	CHECK(tool.Schema()["properties"].contains("after"));

	std::string failure;
	(void)tool.Call(json::object(), failure);
	REQUIRE(failure.empty());
	CHECK(asked.After == 0);
	CHECK(asked.Limit == RENDER_OBSERVATION_DEFAULT_LIMIT);
	CHECK(asked.Subscribe);

	const json reply = tool.Call(
		{{"hook", "render.frame"}, {"world", "main"}, {"after", 9}, {"limit", 4}, {"subscribe", false}},
		failure
	);
	REQUIRE(failure.empty());
	CHECK(asked.Hook == "render.frame");
	CHECK(asked.World == "main");
	CHECK(asked.After == 9);
	CHECK(asked.Limit == 4);
	CHECK_FALSE(asked.Subscribe);
	CHECK(reply["was_recording"] == true);
	CHECK(reply["records"].size() == 1);
	CHECK(reply["next_after"] == 12);
	CHECK(reply["more"] == true);
	CHECK(reply["overwritten"] == 3);

	const size_t answered = calls;
	for (const json &refused : {
			 json::array(),
			 json{{"limit", 0}},
			 json{{"limit", RENDER_OBSERVATION_MAX_LIMIT + 1}},
			 json{{"after", -1}},
			 json{{"hook", 4}},
			 json{{"subscribe", "yes"}},
			 json{{"tick", 1}},
		 }) {
		CAPTURE(refused.dump());
		failure.clear();
		CHECK(tool.Call(refused, failure).is_null());
		CHECK(failure.starts_with("validation_failed: "));
	}
	CHECK(calls == answered);
}

TEST_CASE("the render hook list tool returns the host's hooks", "[control][hooks]") {
	const auto tool = RenderObservationHooksTool([] { return json::array({{{"hook", "render.frame"}}}); });
	std::string failure;
	CHECK(tool.Call(json::object(), failure)["hooks"][0]["hook"] == "render.frame");
	CHECK(failure.empty());
	CHECK(tool.Call({{"world", "main"}}, failure).is_null());
	CHECK(failure.starts_with("validation_failed: "));
}
