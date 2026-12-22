#include <engine/control/Surface.hpp>
#include <engine/render/Renderer.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <client/RenderObservation.hpp>
#include <set>
#include <string>

TEST_SUITE_ID("client.renderobservation")
TEST_DEPENDS("engine.control.renderobservation")
TEST_DEPENDS("engine.render.pipelinerecords")

using namespace engine;
using namespace engine::render;
using nlohmann::json;

TEST_CASE("a render record leaves the program with null for what it did not measure", "[client][hooks]") {
	RenderStageRecord stage;
	stage.Boundary = RenderBoundary::Shadow;
	stage.Source = {.Sequence = 7, .Frame = 3, .World = 1, .WorldName = core::Name("main"), .ViewSlot = 2};
	stage.Available = {RenderField::CpuTime, RenderField::Work};
	stage.CpuMilliseconds = .5;
	stage.Work.UploadedBytes = 64;
	json row = client::RenderRecordJson(stage);
	CHECK(row["hook"] == "render.shadow");
	CHECK(row["sequence"] == 7);
	CHECK(row["frame"] == 3);
	CHECK(row["world"] == "main");
	CHECK(row["view_slot"].is_null());
	CHECK(row["pipeline"].is_null());
	CHECK(row["cpu_milliseconds"] == .5);
	CHECK(row["work"]["uploaded_bytes"] == 64);
	CHECK(row["visible_instances"].is_null());
	CHECK(row["live_bytes"].is_null());
	CHECK(row["outcome"].is_null());
	CHECK(row["counters"]["render.shadow.clears"].is_null());

	RenderNodeRecord pass;
	pass.Boundary = RenderBoundary::PassGpu;
	pass.Name = core::Name("shadow");
	pass.Source.ViewSlot = 2;
	pass.Available = {RenderField::View, RenderField::GpuTime};
	pass.GpuMilliseconds = .25;
	row = client::RenderRecordJson(pass);
	CHECK(row["hook"] == "render.pass-gpu");
	CHECK(row["name"] == "shadow");
	CHECK(row["view_slot"] == 2);
	CHECK(row["gpu_milliseconds"] == .25);
	CHECK(row["cpu_milliseconds"].is_null());
	CHECK(row["work"].is_null());

	row = client::RenderRecordJson({.Sequence = 9, .Release = RenderRelease::DropPortalImage, .Token = 4});
	CHECK(row["hook"] == "render.image-release");
	CHECK(row["token"] == 4);
	CHECK(row["applied"] == false);

	std::set<std::string> hooks;
	size_t counters = 0;
	for (const json &hook : client::RenderHookList()) {
		hooks.insert(hook["hook"].get<std::string>());
		counters += hook["counters"].size();
	}
	CHECK(hooks.size() == RENDER_BOUNDARY_COUNT);
	CHECK(counters == RENDER_COUNTER_COUNT);
}

TEST_CASE("the render record tool is what turns the family on for a client", "[client][hooks]") {
	Renderer renderer;
	control::Surface surface("client", "render observation test");
	std::string failure;
	auto lease = client::ActivateRenderObservationHook(surface.Hooks(), renderer, failure);
	REQUIRE(failure.empty());
	REQUIRE(lease.IsValid());
	const auto tool = std::ranges::find(
		surface.Registered(), std::string("render_observation_records"), &control::Tool::Name
	);
	REQUIRE(tool != surface.Registered().end());

	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));
	json reply = tool->Call(json::object(), failure);
	REQUIRE(failure.empty());
	CHECK(reply["was_recording"] == false);
	CHECK(reply["records"].empty());
	CHECK(RenderHooks(renderer).AskedBy(core::HookConsumer::Control).Has(core::HookFamily::Render));
	CHECK(RenderHooks(renderer).AskedBy(core::HookConsumer::Panel).IsEmpty());

	reply = tool->Call({{"subscribe", false}}, failure);
	REQUIRE(failure.empty());
	CHECK(reply["was_recording"] == true);
	CHECK_FALSE(RenderHooks(renderer).Has(core::HookFamily::Render));

	lease.Close();
	CHECK(surface.Registered().empty());
}
