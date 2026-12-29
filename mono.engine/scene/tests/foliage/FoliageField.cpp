#include <engine/core/Bytes.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/foliage/FoliageField.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <limits>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.foliagefield")
TEST_TIER("fast")

using namespace engine;
using Catch::Approx;

namespace {
	// A square of plants on a metre grid, each turned and tinted differently.
	std::vector<scene::FoliageInstance> Square(int side, float spacing) {
		std::vector<scene::FoliageInstance> plants;
		for (int z = 0; z < side; ++z)
			for (int x = 0; x < side; ++x) {
				const float share = float(x + z * side) / float(side * side);
				plants.push_back(
					scene::MakeFoliageInstance(
						core::CFrame({x * spacing, share, z * spacing}) *
							core::CFrame::Angles(0, share * 6.0f, 0),
						0.5f + share,
						{share, 1.0f, 0.25f},
						share,
						share
					)
				);
			}
		return plants;
	}

	ecs::Entity Field(ecs::Store &store, const char *name) {
		return store.CreateInstance(scene::FoliageFieldClass(), name);
	}
}

TEST_CASE("plants are batched by tile, painted, erased, saved and copied", "[scene][foliage]") {
	scene::RegisterSceneClasses();
	ecs::Store store("foliage");
	const ecs::Entity field = Field(store, "Forest");
	const core::Name pine("Pine");
	const core::Name fern("Fern");

	// A plant reads back as it was made, to the precision it is packed in.
	const core::CFrame stood = core::CFrame({3, 4, 5}) * core::CFrame::Angles(0.3f, 1.2f, -0.4f);
	const auto one = scene::MakeFoliageInstance(stood, 2.0f, {1, 0.5f, 0}, 0.5f, 1.25f);
	const core::CFrame back = scene::FoliageInstanceFrame(one);
	CHECK((back.Position - stood.Position).Magnitude() == 0.0f);
	CHECK((back.VectorToWorldSpace({1, 0, 0}) - stood.VectorToWorldSpace({1, 0, 0})).Magnitude() < 2e-4f);
	CHECK((one.Tint & 0xFF) == 255);
	CHECK((one.Tint >> 8 & 0xFF) == 128);
	CHECK(one.WindWeight == Approx(32768).margin(1));
	CHECK(one.WindPhase == 16384);

	// 100 by 100 plants two metres apart cover sixteen tiles of 64 m.
	REQUIRE(scene::AddFoliage(store, field, pine, Square(100, 2.0f)));
	CHECK(scene::FoliageCount(store, field) == 10'000);
	CHECK(scene::FoliageBatchesOf(store, field).size() == 16);
	for (const scene::FoliageBatch &batch : scene::FoliageBatchesOf(store, field)) {
		CHECK(batch.Key != 0);
		CHECK(batch.Maximum.X - batch.Minimum.X < scene::FOLIAGE_TILE_METRES);
		for (const scene::FoliageInstance &plant : *batch.Instances) {
			CHECK(plant.Position.X >= batch.Minimum.X);
			CHECK(plant.Position.Z <= batch.Maximum.Z);
			CHECK(plant.Scale <= batch.LargestScale);
		}
	}

	// A stroke joins the batches already there and touches no other tile.
	const auto keyOf = [&](size_t index) { return scene::FoliageBatchesOf(store, field)[index].Key; };
	const uint64_t untouched = keyOf(15);
	REQUIRE(scene::AddFoliage(store, field, pine, {scene::MakeFoliageInstance(core::CFrame({1, 0, 1}))}));
	CHECK(scene::FoliageBatchesOf(store, field).size() == 16);
	CHECK(scene::FoliageCount(store, field) == 10'001);
	size_t same = 0;
	for (size_t index = 0; index < 16; ++index)
		same += keyOf(index) == untouched ? 1 : 0;
	CHECK(same == 1);
	REQUIRE(scene::AddFoliage(store, field, fern, Square(4, 1.0f)));
	CHECK(scene::FoliageBatchesOf(store, field).size() == 17);

	// Erasing works in the world, wherever the field stands.
	store.GetMutable<scene::Transform>(field)->Frame = core::CFrame({1000, 0, 0});
	CHECK(scene::EraseFoliage(store, field, {0, 0, 0}, 5.0f) == 0);
	CHECK(scene::EraseFoliage(store, field, {1000, 0, 0}, 0.5f, fern) == 1);
	CHECK(scene::EraseFoliage(store, field, {1000, 0, 0}, 100.0f, fern) == 15);
	CHECK(scene::FoliageBatchesOf(store, field).size() == 16);
	CHECK(scene::EraseFoliage(store, field, {1000, 0, 0}, 1000.0f) == 10'001);
	CHECK(scene::FoliageBatchesOf(store, field).empty());

	// Bad plants are refused by the byte reader and dropped by a stroke.
	std::vector<scene::FoliageInstance> bad = Square(2, 1.0f);
	bad[1].Position.Y = std::numeric_limits<float>::quiet_NaN();
	bad[2].Scale = 0.0f;
	std::vector<scene::FoliageInstance> read;
	CHECK_FALSE(scene::ReadFoliageInstances(scene::PackFoliageInstances(bad), read));
	CHECK(scene::MakeFoliageBatch(pine, bad).Count() == 0);
	CHECK(scene::AddFoliage(store, field, pine, bad));
	CHECK(scene::FoliageCount(store, field) == 2);
	const auto good = Square(3, 1.0f);
	auto bytes = scene::PackFoliageInstances(good);
	CHECK(bytes.size() == good.size() * scene::FOLIAGE_INSTANCE_BYTES);
	REQUIRE(scene::ReadFoliageInstances(bytes, read));
	CHECK(read == good);
	bytes.pop_back();
	CHECK_FALSE(scene::ReadFoliageInstances(bytes, read));

	// A snapshot, which is also what a late joiner is sent, carries the plants.
	const ecs::Entity species = store.CreateInstance(scene::FoliageSpeciesClass(), "Pine");
	REQUIRE(store.SetParent(species, field));
	store.GetMutable<scene::FoliageSpecies>(species)->Meshes[0] = core::Name("trees/pine.mesh");
	store.GetMutable<scene::FoliageSpecies>(species)->Sink = 0.25f;
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	ecs::Store restored("foliage-restored");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	const auto before = scene::FoliageBatchesOf(store, field);
	const auto after = scene::FoliageBatchesOf(restored, field);
	REQUIRE(after.size() == before.size());
	for (size_t index = 0; index < after.size(); ++index) {
		CHECK(after[index].Key == before[index].Key);
		CHECK(*after[index].Instances == *before[index].Instances);
	}
	const auto *found = scene::FindFoliageSpecies(restored, field, pine);
	REQUIRE(found != nullptr);
	CHECK(found->Meshes[0] == core::Name("trees/pine.mesh"));
	CHECK(found->Sink == 0.25f);

	// The same plants through the text a saved document holds.
	std::string text;
	REQUIRE(store.GetProperty(field, core::Name("Plants"), &text, sizeof(text)));
	CHECK_FALSE(text.empty());
	const ecs::Entity copy = Field(store, "Copy");
	REQUIRE(store.SetProperty(copy, core::Name("Plants"), &text, sizeof(text)));
	CHECK(scene::FoliageCount(store, copy) == scene::FoliageCount(store, field));
	const std::string wrong = "not plants";
	CHECK_FALSE(store.SetProperty(copy, core::Name("Plants"), &wrong, sizeof(wrong)));
	CHECK(scene::FoliageCount(store, copy) == 2);

	// A replica is told what it holds.
	store.SetAdoptOnly(true);
	CHECK_FALSE(scene::AddFoliage(store, field, pine, Square(2, 1.0f)));
	CHECK(scene::EraseFoliage(store, field, {1000, 0, 0}, 100.0f) == 0);
}

TEST_CASE("a stroke fills batches as sorting all of its plants does", "[scene][foliage]") {
	scene::RegisterSceneClasses();
	ecs::Store store("foliage-stroke");
	const ecs::Entity field = Field(store, "Forest");
	const core::Name pine("Pine");
	// Two tiles by turns, each with more plants than one batch holds.
	std::vector<scene::FoliageInstance> plants;
	for (size_t index = 0; index < scene::MAX_FOLIAGE_BATCH_INSTANCES * 2 + 10; ++index) {
		const float across = index % 2 == 0 ? 1.0f : scene::FOLIAGE_TILE_METRES + 1.0f;
		plants.push_back(scene::MakeFoliageInstance(core::CFrame({across, float(index) * 0.001f, 1.0f})));
	}
	const auto sorted = scene::BatchFoliage(pine, plants);
	REQUIRE(sorted.size() == 4);
	REQUIRE(scene::AddFoliage(store, field, pine, plants));
	const auto held = scene::FoliageBatchesOf(store, field);
	REQUIRE(held.size() == sorted.size());
	for (size_t index = 0; index < sorted.size(); ++index) {
		CHECK(held[index].Key == sorted[index].Key);
		CHECK(*held[index].Instances == *sorted[index].Instances);
	}
}

TEST_CASE("a species is found under its field first and then the oldest anywhere", "[scene][foliage]") {
	scene::RegisterSceneClasses();
	ecs::Store store("foliage-names");
	const core::Name pine("Pine");
	const auto species = [&](float strength, ecs::Entity parent) {
		const ecs::Entity made = store.CreateInstance(scene::FoliageSpeciesClass(), "Pine");
		store.GetMutable<scene::FoliageSpecies>(made)->WindStrength = strength;
		if (parent != ecs::NULL_ENTITY) REQUIRE(store.SetParent(made, parent));
		return made;
	};
	const ecs::Entity bare = store.CreateInstance(scene::FoliageFieldClass(), "Bare");
	const ecs::Entity own = store.CreateInstance(scene::FoliageFieldClass(), "Own");
	const ecs::Entity oldest = species(1.0f, ecs::NULL_ENTITY);
	species(2.0f, ecs::NULL_ENTITY);
	species(3.0f, own);
	const scene::FoliageSpeciesTable table(store);
	REQUIRE(table.Find(bare, pine) != nullptr);
	CHECK(table.Find(bare, pine)->WindStrength == 1.0f);
	CHECK(table.Find(ecs::NULL_ENTITY, pine)->WindStrength == 1.0f);
	CHECK(table.Find(own, pine)->WindStrength == 3.0f);
	CHECK(table.Find(own, core::Name("Oak")) == nullptr);
	CHECK(table.Find(own, {}) == nullptr);
	store.DestroyInstance(oldest);
	CHECK(scene::FindFoliageSpecies(store, bare, pine)->WindStrength == 2.0f);
}

TEST_CASE("a generated field is rebuilt from its recipe and never saved", "[scene][foliage]") {
	scene::RegisterSceneClasses();
	ecs::Store store("foliage-generated");
	const core::Name generator("test.grid");
	int runs = 0;
	scene::RegisterFoliageGenerator(generator, [&](const scene::FoliageRequest &request) {
		++runs;
		const int side = int(request.Settings.Size.X * request.Settings.Density);
		auto plants = Square(side, 1.0f);
		for (scene::FoliageInstance &plant : plants)
			plant.WindPhase = uint16_t(request.Settings.Seed);
		return scene::BatchFoliage(core::Name("Grass"), std::move(plants));
	});

	const ecs::Entity field = Field(store, "Meadow");
	auto settings = [&]() -> scene::FoliageField & { return *store.GetMutable<scene::FoliageField>(field); };
	settings().Generator = generator;
	settings().Size = {10, 10, 10};
	settings().Seed = 7;
	CHECK(scene::FoliageCount(store, field) == 0);
	CHECK(scene::BuildFoliage(store) == 1);
	CHECK(scene::FoliageCount(store, field) == 100);
	CHECK(scene::FoliageBatchesOf(store, field)[0].Instances->front().WindPhase == 7);

	// Settled until a setting, the place or the generator's own input moves.
	CHECK(scene::BuildFoliage(store) == 0);
	settings().Enabled = false;
	CHECK(scene::BuildFoliage(store) == 0);
	settings().Density = 2.0f;
	CHECK(scene::BuildFoliage(store) == 1);
	CHECK(scene::FoliageCount(store, field) == 400);
	store.GetMutable<scene::Transform>(field)->Frame = core::CFrame({50, 0, 0});
	CHECK(scene::BuildFoliage(store) == 1);
	scene::InvalidateFoliage(store, field);
	CHECK(scene::BuildFoliage(store) == 1);
	CHECK(runs == 4);

	// The snapshot holds the recipe alone, and the reader builds the same plants.
	core::ByteWriter saved;
	REQUIRE(store.Save(saved));
	CHECK(saved.Bytes().size() < 400 * scene::FOLIAGE_INSTANCE_BYTES);
	ecs::Store restored("foliage-generated-restored");
	core::ByteReader loader(saved.Bytes());
	REQUIRE(restored.Load(loader));
	CHECK(scene::FoliageCount(restored, field) == 0);
	CHECK(scene::BuildFoliage(restored) == 1);
	CHECK(scene::FoliageBatchesOf(restored, field)[0].Key == scene::FoliageBatchesOf(store, field)[0].Key);

	// Without a generator the field shows its own plants again.
	settings().Generator = {};
	CHECK(scene::FoliageCount(store, field) == 0);
	CHECK(scene::BuildFoliage(store) == 1);
	CHECK(store.Get<scene::FoliageBuilt>(field)->Batches.empty());

	// An unknown generator shows nothing and is not asked for every frame.
	settings().Generator = core::Name("test.missing");
	CHECK(scene::BuildFoliage(store) == 1);
	CHECK(scene::BuildFoliage(store) == 0);
	scene::RegisterFoliageGenerator(generator, nullptr);
}

namespace {
	// The row a component's reader makes of what its writer wrote.
	template <class Row> Row ThroughBytes(const char *component, const Row &row) {
		const auto &type = ecs::Components::Describe(ecs::Components::Find(core::Name(component)));
		core::ByteWriter bytes;
		type.Write(bytes, &row, 1);
		Row back;
		core::ByteReader reader(bytes.Bytes());
		type.Read(reader, &back, 1);
		CHECK_FALSE(reader.Failed());
		return back;
	}
}

TEST_CASE("foliage that arrives is held to what a script could set", "[scene][foliage][hostile]") {
	scene::RegisterSceneClasses();
	using Species = scene::FoliageSpecies;
	constexpr std::array<std::pair<float Species::*, const char *>, 15> NUMBERS{{
		{&Species::ImpostorDistance, "ImpostorDistance"},
		{&Species::CullDistance, "CullDistance"},
		{&Species::WindStrength, "WindStrength"},
		{&Species::WindFlutter, "WindFlutter"},
		{&Species::AlphaCutoff, "AlphaCutoff"},
		{&Species::Translucency, "Translucency"},
		{&Species::Roughness, "Roughness"},
		{&Species::Spacing, "Spacing"},
		{&Species::MinimumScale, "MinimumScale"},
		{&Species::MaximumScale, "MaximumScale"},
		{&Species::MaximumSlope, "MaximumSlope"},
		{&Species::AlignToGround, "AlignToGround"},
		{&Species::Sink, "Sink"},
		{&Species::ColourVariation, "ColourVariation"},
		{&Species::CrownShade, "CrownShade"},
	}};
	for (const float value : {1.0e30f, -1.0e30f}) {
		INFO("given " << value);
		ecs::Store store("foliage-hostile");
		const ecs::Entity instance = store.CreateInstance(scene::FoliageSpeciesClass(), "Pine");
		Species hostile;
		hostile.LodDistances.fill(value);
		for (const auto &[member, property] : NUMBERS) {
			hostile.*member = value;
			REQUIRE(store.SetProperty(instance, core::Name(property), &value, sizeof(value)));
		}
		const Species back = ThroughBytes("scene.FoliageSpecies", hostile);
		for (const auto &[member, property] : NUMBERS) {
			INFO(property);
			CHECK(back.*member == store.Get<Species>(instance)->*member);
		}
		for (const float distance : back.LodDistances)
			CHECK(distance >= 0.0f);

		const ecs::Entity field = Field(store, "Forest");
		REQUIRE(store.SetProperty(field, core::Name("Density"), &value, sizeof(value)));
		scene::FoliageField dense;
		dense.Density = value;
		CHECK(
			ThroughBytes("scene.FoliageField", dense).Density ==
			store.Get<scene::FoliageField>(field)->Density
		);
	}

	// What is no number shades nothing, whichever way it comes, and that is also what a
	// document without the property loads as.
	CHECK(Species{}.CrownShade == 0.0f);
	for (const float value :
		 {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
		Species hostile;
		hostile.CrownShade = value;
		CHECK(ThroughBytes("scene.FoliageSpecies", hostile).CrownShade == 0.0f);
		ecs::Store store("foliage-shade");
		const ecs::Entity instance = store.CreateInstance(scene::FoliageSpeciesClass(), "Pine");
		REQUIRE(store.SetProperty(instance, core::Name("CrownShade"), &value, sizeof(value)));
		CHECK(store.Get<Species>(instance)->CrownShade == 0.0f);
	}

	// A plant turned no way at all stands upright; its turn has no length to divide by.
	std::vector<scene::FoliageInstance> plants = Square(2, 1.0f);
	const std::array<int16_t, 4> turned = plants[1].Rotation;
	plants[0].Rotation = {};
	const scene::FoliageBatch batch = scene::MakeFoliageBatch(core::Name("Pine"), plants);
	REQUIRE(batch.Count() == plants.size());
	const core::CFrame stands = scene::FoliageInstanceFrame((*batch.Instances)[0]);
	CHECK((stands.VectorToWorldSpace({0, 1, 0}) - core::Vector3{0, 1, 0}).Magnitude() < 1e-4f);
	CHECK((*batch.Instances)[1].Rotation == turned);
}
