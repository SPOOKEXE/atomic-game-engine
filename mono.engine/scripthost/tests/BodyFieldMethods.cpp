// `GpuBodyField`'s methods through a real VM of each language.

#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/environment/GpuBodyField.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.bodyfield")
TEST_TIER("fast")

using namespace engine;
using script::Language;

TEST_CASE("a body field is authored alike from both languages", "[script][bodies]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("body-field");
		const auto workspace = scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local field = Instance.new('GpuBodyField')
field.Name = 'Debris'
field.Parent = workspace
field.MaxBodies = 50000
field.Bounds = Vector3.new(60, 30, 60)
assert(field:SetShape(0, 'Box', Vector3.new(0.4, 0.2, 0.6), { Color = Color3.new(1, 0.5, 0), Layer = 3, Events = 5, ImpulseThreshold = 2 }))
assert(field:SetShape(1, 'Capsule', Vector3.new(0.2, 1, 0.2), { MinimumScale = 0.5 }))
assert(field:SetHull(2, { Vector3.zero, Vector3.new(1, 0, 0), Vector3.new(0, 1, 0), Vector3.new(0, 0, 1) }, { Density = 500 }))
assert(not field:SetShape(8, 'Box', Vector3.one))
assert(not field:SetShape(0, 'Box', Vector3.new(0, 1, 1)))
assert(not field:SetShape(0, 'Box', Vector3.one, { Layer = 32 }))
assert(not field:SetHull(0, { Vector3.zero, Vector3.one }))
assert(not pcall(function() field:SetShape(0, 'Cone', Vector3.one) end))
assert(not pcall(function() field:SetShape(0, 'Box', Vector3.one, { Colour = 1 }) end))
assert(field:Spawn(0, CFrame.new(1, 2, 3), Vector3.new(0, -5, 0), nil, 4))
assert(field:Burst(5000, CFrame.new(0, 9, 0), Vector3.new(4, 4, 4), { Shape = 2, Spread = 6, Seed = 77 }))
assert(field:Impulse(Vector3.new(0, 1, 0), 8, 12))
assert(not field:Burst(0, CFrame.new(0, 9, 0), Vector3.one))
assert(not field:Burst(1.5, CFrame.new(0, 9, 0), Vector3.one))
assert(not field:Impulse(Vector3.zero, -1, 12))
assert(field.RefusedCommands == 0)
local empty = Instance.new('GpuBodyField')
empty.Name = 'Empty'
empty.Parent = workspace
assert(empty:Spawn(0, CFrame.new(1, 2, 3)))
assert(empty:ClearBodies())
assert(not pcall(function() workspace:ClearBodies() end))
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const field = Instance.new('GpuBodyField');
field.Name = 'Debris';
field.Parent = workspace;
field.MaxBodies = 50000;
field.Bounds = Vector3.new(60, 30, 60);
check(field.SetShape(0, 'Box', Vector3.new(0.4, 0.2, 0.6), { Color: Color3.new(1, 0.5, 0), Layer: 3, Events: 5, ImpulseThreshold: 2 }), 'box');
check(field.SetShape(1, 'Capsule', Vector3.new(0.2, 1, 0.2), { MinimumScale: 0.5 }), 'capsule');
check(field.SetHull(2, [Vector3.zero, Vector3.new(1, 0, 0), Vector3.new(0, 1, 0), Vector3.new(0, 0, 1)], { Density: 500 }), 'hull');
check(!field.SetShape(8, 'Box', Vector3.one), 'slot');
check(!field.SetShape(0, 'Box', Vector3.new(0, 1, 1)), 'flat');
check(!field.SetShape(0, 'Box', Vector3.one, { Layer: 32 }), 'layer');
check(!field.SetHull(0, [Vector3.zero, Vector3.one]), 'line');
check(raises(() => field.SetShape(0, 'Cone', Vector3.one)), 'kind');
check(raises(() => field.SetShape(0, 'Box', Vector3.one, { Colour: 1 })), 'option');
check(field.Spawn(0, CFrame.new(1, 2, 3), Vector3.new(0, -5, 0), undefined, 4), 'spawn');
check(field.Burst(5000, CFrame.new(0, 9, 0), Vector3.new(4, 4, 4), { Shape: 2, Spread: 6, Seed: 77 }), 'burst');
check(field.Impulse(Vector3.new(0, 1, 0), 8, 12), 'impulse');
check(!field.Burst(0, CFrame.new(0, 9, 0), Vector3.one), 'none');
check(!field.Burst(1.5, CFrame.new(0, 9, 0), Vector3.one), 'fraction');
check(!field.Impulse(Vector3.zero, -1, 12), 'radius');
check(field.RefusedCommands === 0, 'refused');
const empty = Instance.new('GpuBodyField');
empty.Name = 'Empty';
empty.Parent = workspace;
check(empty.Spawn(0, CFrame.new(1, 2, 3)), 'spawn');
check(empty.ClearBodies(), 'clear');
check(raises(() => workspace.ClearBodies()), 'class');
)";
		const bool ran = runtime->Run(source, "body-field");
		INFO(runtime->LastError());
		REQUIRE(ran);

		const auto *field = store.Get<scene::GpuBodyField>(store.FindFirstChild(workspace, "Debris"));
		REQUIRE(field != nullptr);
		CHECK(field->MaxBodies == 50'000);
		CHECK(field->HalfExtent == core::Vector3{60, 30, 60});
		CHECK(field->Shapes[0].HalfExtent == core::Vector3{0.2f, 0.1f, 0.3f});
		CHECK(field->Shapes[0].Colour == core::Color3{1, 0.5f, 0});
		CHECK(field->Shapes[0].Layer == 8);
		CHECK(field->Shapes[0].Events == 5);
		CHECK(field->Shapes[0].ImpulseThreshold == 2.0f);
		CHECK(field->Shapes[1].Kind == scene::GpuBodyShapeKind::Capsule);
		CHECK(field->Shapes[1].MinimumScale == 0.5f);
		CHECK(field->Shapes[2].Points.size() == 4);
		CHECK(field->Shapes[2].Density == 500.0f);
		REQUIRE(field->Commands.size() == 3);
		CHECK(field->Commands[0].Count == 1);
		CHECK(field->Commands[0].Velocity == core::Vector3{0, -5, 0});
		CHECK(field->Commands[0].Lifetime == 4.0f);
		CHECK(field->Commands[1].Shape == 2);
		CHECK(field->Commands[1].Region == core::Vector3{2, 2, 2});
		CHECK(field->Commands[1].Seed == 77);
		CHECK(field->Commands[2].Kind == scene::GpuBodyCommandKind::Impulse);
		CHECK(store.Get<scene::GpuBodyField>(store.FindFirstChild(workspace, "Empty"))->Commands.empty());

		store.SetAdoptOnly(true);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "workspace:FindFirstChild('Debris'):ClearBodies()"
									   : "workspace.FindFirstChild('Debris').ClearBodies();",
			"body-field-replica"
		));
		CHECK(field->Commands.size() == 3);
	}
}
