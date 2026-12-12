// A raycast result reads the same in both VMs, including a hit on a collider
// that carries no `Surface`.

#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.raycastresult")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE("a hit on a collider with no surface reads Material as an empty string", "[scripting][raycast]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		engine::physics::RegisterPhysicsComponents();
		Store store("raycastresult.material");
		engine::physics::PreparePhysicsWorld(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);

		const bool built = runtime->Run(
			language == Language::Luau ? R"(
local wall = Instance.new('Part')
wall.Name = 'Wall'
wall.Anchored = true
wall.Size = Vector3.new(10, 10, 1)
wall.Position = Vector3.new(0, 0, -10)
wall.Parent = workspace
)"
									   : R"(
const wall = Instance.new('Part');
wall.Name = 'Wall';
wall.Anchored = true;
wall.Size = Vector3.new(10, 10, 1);
wall.Position = Vector3.new(0, 0, -10);
wall.Parent = workspace;
)"
		);
		INFO(runtime->LastError());
		REQUIRE(built);

		// Every collider that is not a part, such as one built by a host, has no
		// surface row; strip the wall's to stand in for one.
		size_t stripped = 0;
		store.Each<engine::scene::Collider>([&](engine::ecs::Entity entity, const engine::scene::Collider &) {
			if (store.Has<engine::scene::Surface>(entity)) {
				store.Remove<engine::scene::Surface>(entity);
				stripped++;
			}
		});
		REQUIRE(stripped == 1);
		engine::physics::SyncBroadphase(store);

		const bool ok = runtime->Run(
			language == Language::Luau ? R"(
local hit = workspace:Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50))
assert(hit ~= nil, 'the ray found nothing')
assert(hit.Instance.Name == 'Wall', 'hit ' .. tostring(hit.Instance))
assert(hit.Material == '', 'Material was ' .. tostring(hit.Material))
local through = workspace:RaycastThroughPortals(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50))
assert(through ~= nil and through.Material == '', 'portal Material was ' .. tostring(through and through.Material))
)"
									   : R"(
const hit = workspace.Raycast(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50));
if (hit === null) throw new Error('the ray found nothing');
if (hit.Instance.Name !== 'Wall') throw new Error('hit ' + hit.Instance.Name);
if (hit.Material !== '') throw new Error('Material was ' + hit.Material);
const through = workspace.RaycastThroughPortals(Vector3.new(0, 0, 0), Vector3.new(0, 0, -50));
if (through === null || through.Material !== '') throw new Error('portal Material differs');
)"
		);
		INFO(runtime->LastError());
		CHECK(ok);
	}
}
