// `Part.Shape` (`Enum.PartType`) and `BasePart.Material` (`Enum.Material`) from
// both languages: the enum names resolve, and each property lands on the
// components it stands for and reads back.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <string>

TEST_SUITE_ID("engine.scripthost.partshapematerial")

using engine::core::Name;
using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE(
	"Part.Shape and Material take Roblox's enums and drive the mesh, collider and surface",
	"[scripting][part]"
) {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		INFO((language == Language::Luau ? "luau" : "javascript"));
		engine::scene::EnsureClassTree();
		engine::scene::RegisterSceneComponents();
		Store store("part_shape_material");
		engine::scene::InstallServices(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const bool luau = language == Language::Luau;
		const std::string end = luau ? "\n" : ";\n";
		// A Luau chunk is its own scope, so each finds the part again; a
		// JavaScript top-level `const` stays declared for later chunks.
		const std::string find = luau ? "local ball = workspace:FindFirstChild('Ball')\n" : "";
		// A fresh part reads Block and Plastic.
		const std::string first =
			luau ? "local ball = Instance.new('Part')\nball.Name = 'Ball'\nball.Parent = workspace\n"
				   "workspace.Name = ball.Shape.Name .. ' ' .. ball.Material.Name\n"
				 : "const ball = Instance.new('Part');\nball.Name = 'Ball';\nball.Parent = workspace;\n"
				   "workspace.Name = ball.Shape.Name + ' ' + ball.Material.Name;\n";
		REQUIRE(runtime->Run(first.c_str()));
		const engine::ecs::Entity workspace = engine::scene::WorkspaceOf(store);
		CHECK(std::string(store.InstanceNameOf(workspace).Text()) == "Block Plastic");

		const std::string set = find + std::string("ball.Shape = Enum.PartType.Ball") + end +
								"ball.Material = Enum.Material.Neon" + end;
		const bool applied = runtime->Run(set.c_str());
		INFO(runtime->LastError());
		REQUIRE(applied);
		const engine::ecs::Entity ball = store.FindFirstChild(workspace, "Ball");
		REQUIRE(ball != engine::ecs::NULL_ENTITY);
		CHECK(store.Get<engine::scene::Visual>(ball)->Mesh == Name("engine.Sphere"));
		CHECK(store.Get<engine::scene::Collider>(ball)->Shape == engine::scene::ShapeKind::Sphere);
		CHECK(store.Get<engine::scene::Surface>(ball)->Material == Name("Neon"));
		const std::string check =
			luau ? "assert(ball.Shape == Enum.PartType.Ball and ball.Material == Enum.Material.Neon)\n"
				 : "if (ball.Shape.Name !== 'Ball' || ball.Material.Name !== 'Neon') throw new Error('read "
				   "back');\n";
		CHECK(runtime->Run((find + check).c_str()));

		// Back to a block: the default cube and a box collider again.
		REQUIRE(runtime->Run((find + "ball.Shape = Enum.PartType.Block" + end).c_str()));
		CHECK_FALSE(store.Get<engine::scene::Visual>(ball)->Mesh.IsValid());
		CHECK(store.Get<engine::scene::Collider>(ball)->Shape == engine::scene::ShapeKind::Box);
		// A member of another enum is refused.
		CHECK_FALSE(runtime->Run((find + "ball.Shape = Enum.Material.Neon" + end).c_str()));
	}
}
