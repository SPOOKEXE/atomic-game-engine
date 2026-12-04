// The `Spline` datatype from both languages: construction with an enum or a
// name, its fields and methods, and refusals. The curve math is asserted in
// `engine.core.spline`.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.spline")
TEST_DEPENDS("engine.core.spline")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &source) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("spline");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		INFO(source);
		if (!runtime->Run(source.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages build and read a spline the same way", "[scripting][spline]") {
	const std::string luau = Answer(Language::Luau, R"(
		local s = Spline.new({ Vector3.new(0, 0, 0), Vector3.new(3, 4, 0) }, Enum.SplineKind.Linear)
		local b = Spline.new({ Vector3.new(0, 0, 0), Vector3.new(0, 1, 0), Vector3.new(1, 1, 0), Vector3.new(1, 0, 0) }, "Bezier")
		local samples = s:Sample(3)
		workspace.Name = `{s.Kind.Name} {s.Length} {s:Position(0.5).X} {samples[2].Y} {#s.Points} {b.SegmentCount} {b:Position(0.5).Y} {s.Closed}`
	)");
	const std::string javascript = Answer(Language::JavaScript, R"(
		const s = Spline.new([Vector3.new(0, 0, 0), Vector3.new(3, 4, 0)], Enum.SplineKind.Linear);
		const b = Spline.new([Vector3.new(0, 0, 0), Vector3.new(0, 1, 0), Vector3.new(1, 1, 0), Vector3.new(1, 0, 0)], "Bezier");
		const samples = s.Sample(3);
		workspace.Name = `${s.Kind.Name} ${s.Length} ${s.Position(0.5).X} ${samples[1].Y} ${s.Points.length} ${b.SegmentCount} ${b.Position(0.5).Y} ${s.Closed}`;
	)");
	CHECK(luau == "Linear 5 1.5 2 2 1 0.75 false");
	CHECK(javascript == luau);
}

TEST_CASE("a spline that cannot be made raises in both languages", "[scripting][spline]") {
	CHECK(Answer(Language::Luau, "Spline.new({Vector3.new()})").find("at least 2") != std::string::npos);
	CHECK(
		Answer(Language::JavaScript, "Spline.new([Vector3.new(0, 0, 0)]);").find("at least 2") !=
		std::string::npos
	);
}
