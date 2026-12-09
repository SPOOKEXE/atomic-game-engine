// `workspace:GetRainExposure` and the `SurfaceWetness` methods, in both VMs.

#include <engine/ecs/Store.hpp>
#include <engine/physics/Broadphase.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/environment/SurfaceWetness.hpp>
#include <engine/script/Runtime.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.rainexposure")

using engine::ecs::Store;
using engine::script::Language;
using engine::script::MakeRuntime;

TEST_CASE("rain exposure is 0 under a roof part and 1 in the open", "[scripting][rain]") {
	for (const auto language : {Language::Luau, Language::JavaScript}) {
		engine::scene::RegisterSceneClasses();
		engine::physics::RegisterPhysicsComponents();
		Store store("rainexposure");
		engine::physics::PreparePhysicsWorld(store);
		const auto runtime = MakeRuntime(store, language);
		REQUIRE(runtime != nullptr);
		const bool built = runtime->Run(
			language == Language::Luau ? R"(
local roof = Instance.new('Part')
roof.Anchored = true
roof.Size = Vector3.new(10, 1, 10)
roof.Position = Vector3.new(0, 5, 0)
roof.Parent = workspace
)"
									   : R"(
const roof = Instance.new('Part');
roof.Anchored = true;
roof.Size = Vector3.new(10, 1, 10);
roof.Position = Vector3.new(0, 5, 0);
roof.Parent = workspace;
)"
		);
		INFO(runtime->LastError());
		REQUIRE(built);
		engine::physics::SyncBroadphase(store);
		const bool ok = runtime->Run(
			language == Language::Luau ? R"(
assert(workspace:GetRainExposure(Vector3.new(0, 0, 0)) == 0, 'under the roof')
assert(workspace:GetRainExposure(Vector3.new(20, 0, 0)) == 1, 'in the open')
assert(workspace:GetRainExposure(Vector3.new(0, 7, 0)) == 1, 'on the roof')
)"
									   : R"(
if (workspace.GetRainExposure(Vector3.new(0, 0, 0)) !== 0) throw new Error('under the roof');
if (workspace.GetRainExposure(Vector3.new(20, 0, 0)) !== 1) throw new Error('in the open');
if (workspace.GetRainExposure(Vector3.new(0, 7, 0)) !== 1) throw new Error('on the roof');
)"
		);
		INFO(runtime->LastError());
		CHECK(ok);
	}
}

TEST_CASE("SurfaceWetness queues splashes, wipes and drops from a script", "[scripting][rain]") {
	engine::scene::RegisterSceneClasses();
	engine::physics::RegisterPhysicsComponents();
	Store store("surfacewetness.methods");
	engine::physics::PreparePhysicsWorld(store);
	const auto runtime = MakeRuntime(store, Language::Luau);
	REQUIRE(runtime != nullptr);
	const bool ok = runtime->Run(R"(
local ball = Instance.new('Part')
ball.Shape = Enum.PartType.Ball
ball.Parent = workspace
local wetness = Instance.new('SurfaceWetness')
wetness.Bead = 0.9
wetness.Parent = ball
wetness:Splash(Vector3.new(0, 0.5, 0), 0.2, 0.7)
wetness:Wipe(Vector3.new(0, 0.5, 0), 0.1)
local drops = buffer.create(10 * 4)
buffer.writef32(drops, 0, 0.5)
buffer.writef32(drops, 4, 0.5)
buffer.writef32(drops, 8, 0.01)
buffer.writef32(drops, 20, 0.25)
buffer.writef32(drops, 24, 0.75)
buffer.writef32(drops, 28, 0.02)
buffer.writef32(drops, 36, -0.1)
wetness:SetDrops(drops)
local reading = wetness:GetWetness()
assert(reading.Readings == 0 and reading.Film == 0, 'nothing has been read back yet')
assert(not pcall(function() wetness:SetDrops(buffer.create(7)) end), 'a broken buffer is refused')
assert(not pcall(function() wetness:Splash(Vector3.new(), -1) end), 'a negative radius is refused')
)");
	INFO(runtime->LastError());
	REQUIRE(ok);
	size_t found = 0;
	store.Each<engine::scene::SurfaceWetnessStrokes>([&](engine::ecs::Entity entity, const auto &strokes) {
		++found;
		CHECK(strokes.Next == 3);
		CHECK(strokes.Recent[1].Amount == 0.7f);
		CHECK(strokes.Recent[2].Kind == engine::scene::WetnessStrokeKind::Wipe);
		const auto *drops = store.Get<engine::scene::SurfaceWetnessDrops>(entity);
		REQUIRE(drops != nullptr);
		REQUIRE(drops->Drops.size() == 2);
		CHECK(drops->Drops[1].Velocity.Y == -0.1f);
		CHECK(store.Get<engine::scene::SurfaceWetness>(entity)->Bead == 0.9f);
	});
	CHECK(found == 1);
}
