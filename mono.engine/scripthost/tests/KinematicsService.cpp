// `KinematicsService` from both languages: arrays of `Vector3` and `CFrame`
// cross in and out, and options read the same. The solvers are asserted in
// `engine.script.kinematics`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.kinematics")
TEST_DEPENDS("engine.core.kinematics")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("kinematics");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages solve chains with the same answers", "[scripting][kinematics]") {
	const std::string luau = Answer(Language::Luau, R"(
		local K = KinematicsService
		local worlds = K:Forward(CFrame.new(), { CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0) })
		local leg = K:TwoBone(Vector3.new(0, 0, 0), Vector3.new(0, -1, 0), Vector3.new(0, -2, 0), Vector3.new(0, -1, 1), Vector3.new(0, 0, 5))
		local chain = K:Fabrik({ Vector3.new(0, 0, 0), Vector3.new(0, 1, 0), Vector3.new(0, 2, 0) }, Vector3.new(1, 1, 0), { Iterations = 32 })
		workspace.Name = `{worlds[3].Position.Y} {leg.Reached} {math.round(leg.Tip.Z * 100)} {#chain.Joints} {chain.Error < 0.01}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const K = KinematicsService;
		const worlds = K.Forward(CFrame.new(), [CFrame.new(), CFrame.new(0, 1, 0), CFrame.new(0, 1, 0)]);
		const leg = K.TwoBone(Vector3.new(0, 0, 0), Vector3.new(0, -1, 0), Vector3.new(0, -2, 0), Vector3.new(0, -1, 1), Vector3.new(0, 0, 5));
		const chain = K.Fabrik([Vector3.new(0, 0, 0), Vector3.new(0, 1, 0), Vector3.new(0, 2, 0)], Vector3.new(1, 1, 0), { Iterations: 32 });
		workspace.Name = `${worlds[2].Position.Y} ${leg.Reached} ${Math.round(leg.Tip.Z * 100)} ${chain.Joints.length} ${chain.Error < 0.01}`;
	)");
	CHECK(luau == "2 true 100 3 true");
	CHECK(javascript == luau);
}

TEST_CASE("an unknown option raises", "[scripting][kinematics]") {
	CHECK(
		Answer(
			Language::Luau,
			"KinematicsService:Fabrik({Vector3.new(), Vector3.new(0, 1, 0)}, Vector3.new(), {Wobble = 1})"
		)
			.find("Wobble") != std::string::npos
	);
}
