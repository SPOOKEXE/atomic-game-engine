// Cloth from both languages: a script builds a group, a lattice and an anchor,
// the world steps it, and the lattice's methods read and move its particles.

#include <engine/deform/ClothSystem.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.cloth")
TEST_DEPENDS("engine.deform.clothsystem")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

namespace {
	std::string Answer(Language language, const std::string &build, const std::string &read) {
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("cloth");
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const auto workspace = engine::scene::WorkspaceOf(store);
		if (!runtime->Run(build.c_str())) return "error: " + std::string(runtime->LastError());
		for (int i = 0; i < 30; ++i)
			engine::deform::StepCloth(store, 1.0f / 60.0f, false);
		if (!runtime->Run(read.c_str())) return "error: " + std::string(runtime->LastError());
		return std::string(store.InstanceNameOf(workspace).Text());
	}
}

TEST_CASE("both languages build cloth and read its particles", "[scripting][cloth]") {
	const std::string luau = Answer(
		Language::Luau,
		R"(
		local group = Instance.new("ClothGroup")
		group.CollideWithParts = false
		group.Parent = workspace
		local lattice = Instance.new("ClothLattice")
		lattice.Columns = 4
		lattice.Rows = 3
		lattice.CFrame = CFrame.new(0, 10, 0)
		lattice.Name = "Sheet"
		lattice.Parent = group
		local anchor = Instance.new("ClothAnchor")
		anchor.Edge = Enum.ClothEdge.Top
		anchor.Parent = lattice
	)",
		R"(
		local lattice = workspace:FindFirstChild("Sheet", true)
		local top = lattice:GetParticle(0, 2)
		local bottom = lattice:GetParticle(0, 0)
		local placed = lattice:PlaceParticle(1, 0, Vector3.new(7, 7, 7))
		workspace.Name = `{#lattice:GetParticles()} {math.round(top.Y)} {bottom.Y < 8} {placed} {lattice:GetParticle(1, 0).X} {lattice:GetParticle(9, 9) == nil}`
	)"
	);
	const std::string javascript = Answer(
		Language::JavaScript,
		R"(
		const group = Instance.new("ClothGroup");
		group.CollideWithParts = false;
		group.Parent = workspace;
		const lattice = Instance.new("ClothLattice");
		lattice.Columns = 4;
		lattice.Rows = 3;
		lattice.CFrame = CFrame.new(0, 10, 0);
		lattice.Name = "Sheet";
		lattice.Parent = group;
		const anchor = Instance.new("ClothAnchor");
		anchor.Edge = Enum.ClothEdge.Top;
		anchor.Parent = lattice;
	)",
		R"(
		const sheet = workspace.FindFirstChild("Sheet", true);
		const top = sheet.GetParticle(0, 2);
		const bottom = sheet.GetParticle(0, 0);
		const placed = sheet.PlaceParticle(1, 0, Vector3.new(7, 7, 7));
		workspace.Name = `${sheet.GetParticles().length} ${Math.round(top.Y)} ${bottom.Y < 8} ${placed} ${sheet.GetParticle(1, 0).X} ${sheet.GetParticle(9, 9) == null}`;
	)"
	);
	CHECK(luau == "12 12 true true 7 true");
	CHECK(javascript == luau);
}
