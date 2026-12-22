// `FoliageField`'s methods through a real VM of each language.

#include <engine/ecs/Store.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/scripthost/Runtime.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

TEST_SUITE_ID("engine.scripthost.foliage")
TEST_TIER("fast")

using namespace engine;
using script::Language;

TEST_CASE("plants are added, read and erased alike from both languages", "[script][foliage]") {
	for (const Language language : {Language::Luau, Language::JavaScript}) {
		scene::RegisterSceneClasses();
		ecs::Store store("foliage-methods");
		const auto workspace = scene::InstallServices(store);
		const auto runtime = script::MakeRuntime(store, language);
		const char *source = language == Language::Luau ? R"(
local field = Instance.new('FoliageField')
field.Name = 'Forest'
field.Parent = workspace
local species = Instance.new('FoliageSpecies')
species.Name = 'Pine'
species.MeshId = 'trees/pine.mesh'
species.Lod1Distance = 40
species.Parent = field
local plants = buffer.create(32 * 10)
for i = 0, 9 do
	local at = i * 32
	buffer.writef32(plants, at, i * 2)
	buffer.writef32(plants, at + 12, 1 + i / 10)
	buffer.writei16(plants, at + 22, 32767)
	buffer.writeu32(plants, at + 24, 0xFF00FF00)
	buffer.writeu16(plants, at + 28, 65535)
end
assert(field:AddPlants('Pine', plants))
assert(field:GetPlantCount() == 10)
assert(buffer.readf32(field:GetPlants('Pine'), 32) == 2)
assert(buffer.len(field:GetPlants('Oak')) == 0)
assert(field:ErasePlants(Vector3.new(0, 0, 0), 3) == 2)
assert(field:ErasePlants(Vector3.new(4, 0, 0), 1, 'Oak') == 0)
assert(not field:AddPlants('Pine', buffer.create(32)))
assert(not field:AddPlants('Pine', buffer.create(31)))
assert(not pcall(function() field:ErasePlants(Vector3.zero, -1) end))
assert(not pcall(function() workspace:GetPlantCount() end))
)"
														: R"(
const check = (good, what) => { if (!good) throw new Error(what); };
const raises = (body) => { try { body(); } catch (_) { return true; } return false; };
const field = Instance.new('FoliageField');
field.Name = 'Forest';
field.Parent = workspace;
const species = Instance.new('FoliageSpecies');
species.Name = 'Pine';
species.MeshId = 'trees/pine.mesh';
species.Lod1Distance = 40;
species.Parent = field;
const plants = new ArrayBuffer(32 * 10);
const view = new DataView(plants);
for (let i = 0; i < 10; i++) {
	const at = i * 32;
	view.setFloat32(at, i * 2, true);
	view.setFloat32(at + 12, 1 + i / 10, true);
	view.setInt16(at + 22, 32767, true);
	view.setUint32(at + 24, 0xFF00FF00, true);
	view.setUint16(at + 28, 65535, true);
}
check(field.AddPlants('Pine', plants), 'add');
check(field.GetPlantCount() === 10, 'count');
check(new DataView(field.GetPlants('Pine')).getFloat32(32, true) === 2, 'read');
check(field.GetPlants('Oak').byteLength === 0, 'other species');
check(field.ErasePlants(Vector3.new(0, 0, 0), 3) === 2, 'erase');
check(field.ErasePlants(Vector3.new(4, 0, 0), 1, 'Oak') === 0, 'erase other');
check(!field.AddPlants('Pine', new ArrayBuffer(32)), 'no scale');
check(!field.AddPlants('Pine', new ArrayBuffer(31)), 'part of a plant');
check(raises(() => field.ErasePlants(Vector3.zero, -1)), 'radius');
check(raises(() => workspace.GetPlantCount()), 'class');
)";
		const bool ran = runtime->Run(source, "foliage");
		INFO(runtime->LastError());
		REQUIRE(ran);

		const auto field = store.FindFirstChild(workspace, "Forest");
		CHECK(scene::FoliageCount(store, field) == 8);
		const auto batches = scene::FoliageBatchesOf(store, field);
		REQUIRE(batches.size() == 1);
		CHECK(batches[0].Species == core::Name("Pine"));
		CHECK(batches[0].Instances->front().Position == core::Vector3{4, 0, 0});
		const auto *species = scene::FindFoliageSpecies(store, field, core::Name("Pine"));
		REQUIRE(species != nullptr);
		CHECK(species->LodDistances[0] == 40.0f);

		store.SetAdoptOnly(true);
		CHECK_FALSE(runtime->Run(
			language == Language::Luau ? "workspace:FindFirstChild('Forest'):ErasePlants(Vector3.zero, 9)"
									   : "workspace.FindFirstChild('Forest').ErasePlants(Vector3.zero, 9);",
			"foliage-replica"
		));
		CHECK(scene::FoliageCount(store, field) == 8);
	}
}
