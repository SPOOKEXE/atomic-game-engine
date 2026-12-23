// The foliage brush: where a stroke plants, what it leaves alone, and undo.

#include "FoliageBrush.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/Game.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/physics/Pipeline.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <studio/Commands.hpp>
#include <vector>

TEST_SUITE_ID("studio.foliage_brush")
TEST_DEPENDS("engine.scene.foliagefield")

using engine::core::CFrame;
using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;
using engine::scene::FoliageField;
using engine::scene::FoliageSpecies;

namespace {
	Entity Make(Store &store, const char *kind, const char *name, Entity parent) {
		const Entity made = store.CreateInstance(engine::ecs::Classes::Find(Name(kind)), name);
		REQUIRE(made != engine::ecs::NULL_ENTITY);
		REQUIRE(store.SetParent(made, parent));
		return made;
	}

	// The plants of a field where they stand in the world.
	std::vector<CFrame> Standing(const Store &store, Entity field) {
		std::vector<CFrame> out;
		const CFrame home = store.Get<engine::scene::Transform>(field)->Frame;
		for (const auto &batch : store.Get<FoliageField>(field)->Batches)
			for (const auto &plant : *batch.Instances)
				out.push_back(home * engine::scene::FoliageInstanceFrame(plant));
		return out;
	}
}

TEST_CASE("a foliage stroke plants the ground once and undo takes it back", "[studio][foliage]") {
	engine::parallel::Jobs::Start(1);
	engine::game::RegisterGameClasses();
	engine::physics::RegisterPhysicsComponents();
	{
		engine::world::Universe universe;
		const auto world = universe.Create({.Name = Name("Meadow")});
		studio::CommandLog commands(universe);
		Entity field, pine, fern;
		universe.Enter(world, [&](Store &store) {
			// As the editor does for every world it opens.
			engine::physics::PreparePhysicsWorld(store);
			const Entity workspace = engine::scene::InstallServices(store);
			const auto slab = [&](const char *name, CFrame frame, Vector3 half) {
				const Entity part = Make(store, "Part", name, workspace);
				store.GetMutable<engine::scene::Transform>(part)->Frame = frame;
				const Vector3 size = half * 2.0f;
				REQUIRE(store.SetProperty(part, Name("Size"), &size, sizeof(size)));
				const bool still = true;
				REQUIRE(store.SetProperty(part, Name("Anchored"), &still, sizeof(still)));
			};
			slab("Ground", CFrame(Vector3{0.0f, -1.0f, 0.0f}), {40.0f, 1.0f, 40.0f});
			// Steeper than a pine stands on, and long enough that a dab in the middle
			// does not meet its ends, which are not.
			CFrame steep = CFrame::Angles(0.0f, 0.0f, 1.0f);
			steep.Position = {90.0f, 0.0f, 0.0f};
			slab("Cliff", steep, {40.0f, 1.0f, 40.0f});
			field = Make(store, "FoliageField", "Wood", workspace);
			CFrame turned = CFrame::Angles(0.0f, 0.7f, 0.0f);
			turned.Position = {5.0f, 3.0f, -2.0f};
			store.GetMutable<engine::scene::Transform>(field)->Frame = turned;
			pine = Make(store, "FoliageSpecies", "Pine", field);
			fern = Make(store, "FoliageSpecies", "Fern", field);
			store.GetMutable<FoliageSpecies>(pine)->Spacing = 2.0f;
			store.GetMutable<FoliageSpecies>(fern)->Spacing = 0.7f;
		});

		studio::FoliageBrushSettings brush;
		brush.Radius = 12.0f;
		const auto dab = [&](Entity species, const Vector3 &at) {
			studio::FoliageDab did;
			universe.Enter(world, [&](Store &store) {
				did = studio::DabFoliage(store, field, species, {at, {0.0f, 1.0f, 0.0f}}, brush);
			});
			return did;
		};
		const auto plants = [&] {
			std::vector<CFrame> out;
			universe.Enter(world, [&](Store &store) { out = Standing(store, field); });
			return out;
		};

		const size_t first = dab(pine, {}).Added;
		// A disc of 24 m holds between a loose and a tight packing of 2 m discs.
		CHECK(first > 60);
		CHECK(first < 131);
		const std::vector<CFrame> stood = plants();
		REQUIRE(stood.size() == first);
		for (size_t at = 0; at < stood.size(); at++) {
			CHECK(std::hypot(stood[at].Position.X, stood[at].Position.Z) <= 12.01f);
			CHECK(stood[at].Position.Y == Catch::Approx(-0.05f).margin(0.01f));
			for (size_t other = 0; other < at; other++)
				CHECK((stood[at].Position - stood[other].Position).Magnitude() > 1.99f);
		}
		// Over the same ground again adds nothing, another kind grows between, and
		// a neighbouring dab keeps the distance across the edge.
		CHECK(dab(pine, {}).Added == 0);
		CHECK(dab(fern, {}).Added > first);
		CHECK(dab(pine, {10.0f, 0.0f, 0.0f}).Added > 0);
		std::vector<Vector3> pines;
		universe.Enter(world, [&](Store &store) {
			for (const auto &batch : store.Get<FoliageField>(field)->Batches)
				if (batch.Species == Name("Pine"))
					for (const auto &plant : *batch.Instances)
						pines.push_back(plant.Position);
		});
		float nearest = 100.0f;
		for (size_t at = 0; at < pines.size(); at++)
			for (size_t other = 0; other < at; other++)
				nearest = std::min(nearest, (pines[at] - pines[other]).Magnitude());
		CHECK(nearest > 1.99f);

		// Nothing in the air and nothing on the cliff.
		CHECK(dab(pine, {0.0f, 0.0f, 300.0f}).Added == 0);
		CHECK(dab(pine, {90.0f, 0.0f, 0.0f}).Added == 0);
		universe.Enter(world, [&](Store &store) {
			store.GetMutable<FoliageSpecies>(pine)->MaximumSlope = 80.0f;
			store.GetMutable<FoliageSpecies>(pine)->AlignToGround = 1.0f;
		});
		brush.Mode = studio::FoliageBrushMode::Place;
		universe.Enter(world, [&](Store &store) {
			const Vector3 lean = CFrame::Angles(0.0f, 0.0f, 1.0f).VectorToWorldSpace({0.0f, 1.0f, 0.0f});
			const size_t before = Standing(store, field).size();
			CHECK(studio::DabFoliage(store, field, pine, {{90.0f, 0.0f, 0.0f}, lean}, brush).Added == 1);
			const auto now = Standing(store, field);
			REQUIRE(now.size() == before + 1);
			const auto leans = std::ranges::count_if(now, [&](const CFrame &plant) {
				return plant.VectorToWorldSpace({0.0f, 1.0f, 0.0f}).Dot(lean) > 0.999f;
			});
			CHECK(leans == 1);
		});

		// A slope a plant can stand on is planted once as well, out to the low end of
		// the dab, two radii away.
		{
			const Vector3 lean = CFrame::Angles(0.0f, 0.0f, 1.0f).VectorToWorldSpace({0.0f, 1.0f, 0.0f});
			const studio::FoliageBrushSettings steep{.Radius = 10.0f};
			universe.Enter(world, [&](Store &store) {
				const studio::FoliageGround on{{90.0f, 0.0f, 0.0f}, lean};
				store.GetMutable<FoliageSpecies>(fern)->MaximumSlope = 80.0f;
				CHECK(studio::DabFoliage(store, field, fern, on, steep).Added > 200);
				CHECK(studio::DabFoliage(store, field, fern, on, steep).Added == 0);
			});
		}

		// One stroke is one step back, and the plants come back as they were.
		const auto packed = [&] {
			std::vector<std::vector<engine::scene::FoliageInstance>> out;
			universe.Enter(world, [&](Store &store) {
				for (const auto &batch : store.Get<FoliageField>(field)->Batches)
					out.push_back(*batch.Instances);
			});
			return out;
		};
		const auto whole = packed();
		const std::vector<CFrame> before = plants();
		std::vector<engine::scene::FoliageBatch> was;
		universe.Enter(world, [&](Store &store) { was = store.Get<FoliageField>(field)->Batches; });
		brush.Mode = studio::FoliageBrushMode::Erase;
		brush.Radius = 5.0f;
		const size_t gone = dab(pine, {}).Erased;
		CHECK(gone > 5);
		brush.OnlySpecies = false;
		CHECK(dab(pine, {}).Erased > gone);
		universe.Enter(world, [&](Store &store) {
			CHECK(commands.RecordFoliage(store, world, field, was, "Erase foliage"));
			CHECK_FALSE(commands.RecordFoliage(
				store, world, field, store.Get<FoliageField>(field)->Batches, "Erase foliage"
			));
		});
		const auto rest = packed();
		CHECK(plants().size() < before.size());
		REQUIRE(commands.Undo());
		CHECK(packed() == whole);
		REQUIRE(commands.Redo());
		CHECK(packed() == rest);

		// A drag dabs each quarter of a radius, holding still adds nothing, and all
		// of it is one step back.
		universe.Enter(world, [&](Store &store) {
			REQUIRE(engine::scene::SetFoliageBatches(store, field, {}));
			const studio::FoliageBrushSettings drag{.Radius = 8.0f};
			studio::FoliageBrushPanel::Stroke stroke;
			stroke.Field = field;
			size_t dabs = 0;
			for (int step = 0; step <= 40; step++)
				dabs += stroke.Dab(
					store, fern, {{-10.0f + float(step) * 0.5f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}, drag
				);
			CHECK(dabs == 9);
			CHECK_FALSE(stroke.Dab(store, fern, {{10.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}, drag));
			CHECK(stroke.Added == Standing(store, field).size());
			CHECK(stroke.Added > 500);
			CHECK_FALSE(stroke.Refused);
			CHECK(commands.RecordFoliage(store, world, field, stroke.Before, "Paint foliage"));
		});
		const auto painted = packed();
		REQUIRE(commands.Undo());
		CHECK(packed().empty());
		REQUIRE(commands.Redo());
		CHECK(packed() == painted);

		// A full field takes nothing, keeps what it has and says so.
		universe.Enter(world, [&](Store &store) {
			const auto one = engine::scene::MakeFoliageBatch(
				Name("Fern"), {engine::scene::MakeFoliageInstance(CFrame(Vector3{500.0f, 0.0f, 500.0f}))}
			);
			REQUIRE(
				engine::scene::SetFoliageBatches(
					store, field, std::vector(engine::scene::MAX_FOLIAGE_BATCHES, one)
				)
			);
			studio::FoliageBrushPanel::Stroke stroke;
			stroke.Field = field;
			CHECK(stroke.Dab(store, pine, {}, brush = {.Radius = 8.0f}));
			CHECK(stroke.Refused);
			CHECK(stroke.Added == 0);
			CHECK(stroke.Describe().starts_with("This field is full"));
			CHECK(store.Get<FoliageField>(field)->Batches.size() == engine::scene::MAX_FOLIAGE_BATCHES);
		});

		// Half the density is about half the ferns, always the same ones.
		universe.Enter(world, [&](Store &store) {
			REQUIRE(engine::scene::SetFoliageBatches(store, field, {}));
		});
		brush = {.Radius = 12.0f};
		const size_t full = dab(fern, {}).Added;
		universe.Enter(world, [&](Store &store) {
			REQUIRE(engine::scene::SetFoliageBatches(store, field, {}));
		});
		brush.Density = 0.3f;
		const size_t thin = dab(fern, {}).Added;
		CHECK(thin > full / 4);
		CHECK(thin < full * 3 / 4);
		CHECK(dab(fern, {}).Added == 0);
	}
	engine::parallel::Jobs::Stop();
}

TEST_CASE("a plant on a ceiling or a wall stands straight and is turned by chance", "[studio][foliage]") {
	FoliageSpecies species;
	for (const float align : {0.0f, 0.5f, 1.0f})
		for (const Vector3 &normal :
			 {Vector3{0.0f, -1.0f, 0.0f}, Vector3{1.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, -1.0f}}) {
			Vector3 facings;
			for (uint32_t seed = 0; seed < 64; seed++) {
				species.AlignToGround = align;
				const CFrame frame = engine::scene::FoliageInstanceFrame(
					studio::StandFoliage(species, {}, {{1.0f, 2.0f, 3.0f}, normal}, seed)
				);
				const Vector3 up = frame.VectorToWorldSpace({0.0f, 1.0f, 0.0f});
				INFO(align << " to " << normal.X << " " << normal.Y << " " << normal.Z << ", seed " << seed);
				facings = facings + frame.VectorToWorldSpace({0.0f, 0.0f, 1.0f});
				CHECK((frame.Position - Vector3{1.0f, 2.0f, 3.0f}).Magnitude() < 1.0f);
				CHECK(up.Magnitude() == Catch::Approx(1.0f).margin(0.001f));
				const Vector3 wanted = Vector3{0.0f, 1.0f, 0.0f}.Lerp(normal, align);
				if (wanted.Magnitude() > 0.01f)
					CHECK(up.Dot(wanted.Unit()) > 0.999f);
				else
					CHECK(up.Y > 0.999f);
			}
			// They look every way, so together nowhere.
			INFO(align << " to " << normal.X << " " << normal.Y << " " << normal.Z);
			CHECK(facings.Magnitude() < 48.0f);
		}
}

TEST_CASE("a foliage dab stays on the level it points at", "[studio][foliage]") {
	engine::parallel::Jobs::Start(1);
	engine::game::RegisterGameClasses();
	engine::physics::RegisterPhysicsComponents();
	{
		engine::world::Universe universe;
		const auto world = universe.Create({.Name = Name("Village")});
		universe.Enter(world, [&](Store &store) {
			engine::physics::PreparePhysicsWorld(store);
			const Entity workspace = engine::scene::InstallServices(store);
			const auto slab = [&](CFrame frame, Vector3 size) {
				const Entity part = Make(store, "Part", "Slab", workspace);
				store.GetMutable<engine::scene::Transform>(part)->Frame = frame;
				REQUIRE(store.SetProperty(part, Name("Size"), &size, sizeof(size)));
				const bool still = true;
				REQUIRE(store.SetProperty(part, Name("Anchored"), &still, sizeof(still)));
			};
			// A street: a roof on nothing, a bridge that is narrower than the brush, a
			// house of solid stone, and a hill with a flat roof over it. Each far from
			// the others, all on ground at zero.
			slab(CFrame(Vector3{0.0f, -1.0f, 0.0f}), {200.0f, 2.0f, 60.0f});
			slab(CFrame(Vector3{-60.0f, 4.0f, 0.0f}), {30.0f, 0.4f, 30.0f});
			slab(CFrame(Vector3{0.0f, 3.0f, 0.0f}), {6.0f, 0.4f, 40.0f});
			slab(CFrame(Vector3{60.0f, 4.0f, 0.0f}), {6.0f, 8.0f, 6.0f});
			CFrame hill = CFrame::Angles(0.0f, 0.0f, 0.35f);
			const Vector3 lean = hill.VectorToWorldSpace({0.0f, 1.0f, 0.0f});
			hill.Position = Vector3{0.0f, 0.0f, 200.0f} - lean;
			slab(hill, {60.0f, 2.0f, 60.0f});
			slab(CFrame(Vector3{0.0f, 5.2f, 200.0f}), {60.0f, 0.4f, 60.0f});

			const Entity field = Make(store, "FoliageField", "Wood", workspace);
			const Entity fern = Make(store, "FoliageSpecies", "Fern", field);
			store.GetMutable<FoliageSpecies>(fern)->Spacing = 1.0f;
			store.GetMutable<FoliageSpecies>(fern)->Sink = 0.0f;
			const studio::FoliageBrushSettings brush{.Radius = 10.0f};
			const auto dab = [&](const Vector3 &at, const Vector3 &normal = {0.0f, 1.0f, 0.0f}) {
				REQUIRE(engine::scene::SetFoliageBatches(store, field, {}));
				const auto did = studio::DabFoliage(store, field, fern, {at, normal}, brush);
				CHECK_FALSE(did.Refused);
				const std::vector<CFrame> out = Standing(store, field);
				CHECK(out.size() == did.Added);
				return out;
			};
			const auto low = [](const CFrame &plant) { return std::abs(plant.Position.Y) < 0.05f; };

			// The open ground says how many plants a whole dab is.
			const size_t whole = dab({30.0f, 0.0f, 0.0f}).size();
			CHECK(whole > 150);
			for (const Vector3 &under : {Vector3{-60.0f, 0.0f, 0.0f}, Vector3{0.0f, 0.0f, 0.0f}}) {
				const std::vector<CFrame> plants = dab(under);
				INFO("under " << under.X);
				CHECK(std::ranges::all_of(plants, low));
				CHECK(plants.size() > whole * 9 / 10);
			}
			// From above the same brush plants the roof.
			const std::vector<CFrame> roof = dab({-60.0f, 4.2f, 0.0f});
			CHECK(roof.size() > whole * 9 / 10);
			CHECK(std::ranges::none_of(roof, low));
			// Beside the house: neither on it nor in it.
			const std::vector<CFrame> beside = dab({54.0f, 0.0f, 0.0f});
			CHECK(beside.size() > whole / 2);
			CHECK(std::ranges::all_of(beside, low));
			CHECK(std::ranges::none_of(beside, [](const CFrame &plant) {
				return std::abs(plant.Position.X - 60.0f) < 3.0f && std::abs(plant.Position.Z) < 3.0f;
			}));
			// Up and down the hill, and never on what is over it.
			const std::vector<CFrame> slope = dab({0.0f, 0.0f, 200.0f}, lean);
			CHECK(slope.size() > whole * 9 / 10);
			CHECK(std::ranges::all_of(slope, [&](const CFrame &plant) {
				return std::abs((plant.Position - Vector3{0.0f, 0.0f, 200.0f}).Dot(lean)) < 0.05f;
			}));
			// A stone in the middle that leans does not tilt the ground round it.
			CHECK(dab({30.0f, 0.0f, 0.0f}, lean).size() == whole);

			// A field with no room left says so, and keeps what it has.
			std::vector<engine::scene::FoliageInstance> many(
				engine::scene::MAX_FOLIAGE_BATCH_INSTANCES,
				engine::scene::MakeFoliageInstance(CFrame(Vector3{0.0f, 0.0f, 0.0f}), 1.0f)
			);
			const std::vector<engine::scene::FoliageBatch> full(
				engine::scene::MAX_FOLIAGE_INSTANCES / engine::scene::MAX_FOLIAGE_BATCH_INSTANCES,
				engine::scene::MakeFoliageBatch(Name("Fern"), std::move(many))
			);
			REQUIRE(engine::scene::SetFoliageBatches(store, field, full));
			const auto refused =
				studio::DabFoliage(store, field, fern, {{30.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}}, brush);
			CHECK(refused.Refused);
			CHECK(refused.Added == 0);
			CHECK(engine::scene::FoliageCount(store, field) == engine::scene::MAX_FOLIAGE_INSTANCES);

			studio::FoliageBrushPanel::Stroke stroke;
			CHECK(stroke.Describe().empty());
			stroke.Refused = true;
			CHECK(stroke.Describe().starts_with("This field is full"));
			stroke.Added = 12;
			CHECK(stroke.Describe().starts_with("12 planted. This field is full"));
		});
	}
	engine::parallel::Jobs::Stop();
}
