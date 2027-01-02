// Counts the draw rows a collection makes, and checks that a list kept up row by
// row is the one a collection from nothing builds.

#include <engine/core/Metrics.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/render/presentation/WorldPresentation.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Interpolation.hpp>
#include <engine/scene/Part.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/WorldMembership.hpp>
#include <engine/scene/cameras/Visibility.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/scene/lod/LevelOfDetail.hpp>
#include <engine/scene/materials/SurfaceAppearance.hpp>
#include <engine/testing/CountedWork.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstring>
#include <random>
#include <vector>

TEST_SUITE_ID("engine.render.drawlistrows")
TEST_DEPENDS("engine.render.presentationsourcedamage")

namespace {
	using namespace engine;

	// A world of parts, some of them limbs of one root.
	struct World {
		ecs::Store Store;
		ecs::Entity Workspace;
		std::vector<ecs::Entity> Parts;

		World(const char *name, size_t parts, size_t limbEach = 4) : Store(name) {
			Store.SetResource(render::DrawList{});
			Workspace = scene::InstallServices(Store);
			for (size_t part = 0; part < parts; part++)
				Add(part % limbEach == 0);
			Collect(1.0f);
		}

		void Add(bool limb) {
			const ecs::Entity part = scene::MakePart(Store, scene::PartDesc{});
			REQUIRE(Store.SetParent(part, Workspace));
			if (limb) {
				scene::CharacterLimb worn;
				worn.Root = Workspace;
				Store.Set(part, worn);
			}
			Parts.push_back(part);
		}

		render::DrawList &Collect(float alpha) {
			scene::SyncRendered(Store);
			Store.SetFrame(1.0f / 240.0f, alpha);
			render::CollectInstances(Store);
			return *Store.ResourceMutable<render::DrawList>();
		}

		// What a row look is written through, as a script's property write does.
		template <class Component, class Change> void Write(size_t part, Change change) {
			const Component *held = Store.Get<Component>(Parts[part]);
			Component value = held == nullptr ? Component{} : *held;
			change(value);
			Store.Set(Parts[part], value);
		}
	};

	// The same rows, in whatever order: a body that wakes and sleeps changes its place in
	// the tables of the world, which is no reason to make a list again.
	void CheckSame(const render::DrawList &keptList, const render::DrawList &builtList) {
		struct {
			std::vector<scene::DrawInstance> Instances;
		} kept{keptList.Instances}, built{builtList.Instances};
		std::ranges::sort(kept.Instances, {}, &scene::DrawInstance::Source);
		std::ranges::sort(built.Instances, {}, &scene::DrawInstance::Source);
		REQUIRE(kept.Instances.size() == built.Instances.size());
		REQUIRE(scene::SignatureOf(kept.Instances) == scene::SignatureOf(built.Instances));
		// What the signature leaves out.
		const bool same =
			std::ranges::equal(kept.Instances, built.Instances, [](const auto &a, const auto &b) {
				return a.Source == b.Source && a.Rig == b.Rig && a.Cuts == b.Cuts &&
					   a.Effects.Count == b.Effects.Count && a.PackedPbrMap == b.PackedPbrMap;
			});
		REQUIRE(same);
	}
}

TEST_CASE(
	"a collection makes the rows that were written and no others", "[render][presentation][draw-list]"
) {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	constexpr size_t PARTS = 1000;
	World world("draw-list-rows", PARTS);
	// One part nobody can see, as most scenes have.
	world.Write<scene::Visual>(7, [](scene::Visual &visual) { visual.Transparency = 1.0f; });
	render::DrawList &list = world.Collect(1.0f);
	REQUIRE(list.Instances.size() == PARTS - 1);

	const auto work = [&](float alpha) {
		const uint64_t made = list.RowsMade;
		const uint64_t placed = list.RowsPlaced;
		const uint64_t revision = list.RowsRevision;
		world.Collect(alpha);
		return std::array{
			list.RowsMade - made, list.RowsPlaced - placed, uint64_t(list.RowsRevision != revision)
		};
	};
	using Work = std::array<uint64_t, 3>;

	// Nothing moved, whether or not a tick cleared the marks.
	CHECK(work(1.0f) == Work{0, 0, 0});
	world.Store.ClearChanges();
	CHECK(work(0.5f) == Work{0, 0, 0});

	// One recoloured part, seen before and after its mark is cleared.
	const auto paint = [&](size_t part, float red) {
		world.Write<scene::Visual>(part, [red](scene::Visual &visual) { visual.Tint.R = red; });
	};
	paint(20, 0.25f);
	CHECK(work(0.5f) == Work{1, 0, 1});
	// The one that was already seen is listed again, as its mark is cleared along
	// with one nobody saw.
	paint(21, 0.25f);
	world.Store.ClearChanges();
	CHECK(work(0.5f) == Work{2, 0, 1});
	// One written before a tick and one after it.
	paint(22, 0.5f);
	world.Store.ClearChanges();
	paint(23, 0.5f);
	CHECK(work(0.5f) == Work{2, 0, 1});
	CHECK(work(0.5f) == Work{0, 0, 0});

	// Written with what it has, it is looked at, and no picture has to look at the list again.
	paint(23, 0.5f);
	CHECK(work(0.5f) == Work{1, 0, 0});
	paint(23, 0.75f);
	CHECK(work(0.5f) == Work{1, 0, 1});

	// The unseen part's look and place change no row.
	world.Store.ClearChanges();
	world.Write<scene::Visual>(7, [](scene::Visual &visual) { visual.Tint.R = 0.1f; });
	CHECK(work(0.5f) == Work{1, 0, 0});
	world.Write<scene::Transform>(7, [](scene::Transform &at) { at.Frame.Position.X = 4.0f; });
	CHECK(work(0.5f) == Work{0, PARTS, 0});
	// It hides no movement: a picture between two ticks places the rows that move.
	world.Write<scene::Transform>(30, [](scene::Transform &at) { at.Frame.Position.X = 8.0f; });
	CHECK(work(0.25f) == Work{0, PARTS, 1});
	CHECK(work(0.5f) == Work{0, 1, 1});
	CHECK(work(0.75f) == Work{0, 1, 1});
	const auto row = std::ranges::find(list.Instances, world.Parts[30].Id, &scene::DrawInstance::Source);
	REQUIRE(row != list.Instances.end());
	CHECK(row->Frame.Position.X == 6.0f);

	// A tick in which nothing goes on, and a picture of it.
	const auto settle = [&] {
		scene::CapturePreviousTransforms(world.Store);
		world.Store.ClearChanges();
		// The parts that stand still are let go by a look that knows of a write.
		world.Write<scene::Transform>(30, [](scene::Transform &) {});
		(void)work(1.0f);
		world.Store.ClearChanges();
		(void)work(1.0f);
	};
	// Shown again, it gets the row that is not there, and no other is made.
	settle();
	world.Write<scene::Visual>(7, [](scene::Visual &visual) { visual.Transparency = 0.0f; });
	CHECK(work(1.0f) == Work{1, 0, 1});
	CHECK(list.Instances.size() == PARTS);
	CHECK(list.Instances.back().Source == world.Parts[7].Id);
	CHECK(list.Written.Replaced);
	CHECK(list.Written.Had == PARTS - 1);
	CHECK(list.Written.TellsPlaces(list.RowsRevision));
	CHECK_FALSE(list.Written.TellsLooks(list.RowsRevision));
	// The last row stands where one is taken out.
	const uint64_t last = list.Instances.back().Source;
	settle();
	world.Write<scene::Visual>(20, [](scene::Visual &visual) { visual.Transparency = 1.0f; });
	CHECK(work(1.0f) == Work{1, 0, 1});
	CHECK(list.Instances.size() == PARTS - 1);
	REQUIRE(list.Written.Listed().size() == 1);
	CHECK(list.Instances[list.Written.Listed()[0]].Source == last);
	// Hidden and shown again as one thing, which is a row less and a row more.
	for (const size_t many : {size_t{1}, size_t{100}}) {
		INFO(many << " hidden");
		for (const bool shown : {false, true}) {
			settle();
			for (size_t part = 100; part < 100 + many; part++)
				world.Write<scene::Visual>(part, [&](scene::Visual &visual) { visual.Visible = shown; });
			CHECK(work(1.0f) == Work{shown ? many : 0, 0, 1});
			CHECK(list.Instances.size() == PARTS - 1 - (shown ? 0 : many));
		}
	}
	settle();
	// The first distance has all looked at, as nobody knew who stands below whom.
	world.Write<scene::LODHider>(200, [](scene::LODHider &hider) { hider.Distance = 40.0f; });
	CHECK(work(1.0f)[0] == PARTS);
	settle();
	world.Write<scene::LODHider>(200, [](scene::LODHider &hider) { hider.Distance = 50.0f; });
	CHECK(work(1.0f) == Work{1, 0, 1});
	settle();
	world.Write<scene::LODHider>(201, [](scene::LODHider &hider) { hider.Distance = 50.0f; });
	world.Store.ClearChanges();
	// The one that was already seen is listed again, for the same reason as above.
	CHECK(work(1.0f) == Work{2, 0, 1});
	settle();
	world.Store.Remove<scene::LODHider>(world.Parts[200]);
	CHECK(work(1.0f) == Work{1, 0, 1});
}

TEST_CASE("one part that moves has no other placed", "[render][presentation][draw-list]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	constexpr size_t PARTS = 1000, LIMBS = 5;
	World world("draw-list-places", PARTS, PARTS / LIMBS);
	render::DrawList &list = world.Collect(1.0f);
	const auto placed = [&](float alpha) {
		return engine::testing::CountWork([&] { world.Collect(alpha); })["render.draws.place"];
	};
	const auto put = [&](size_t part, float x) {
		world.Write<scene::Transform>(part, [x](scene::Transform &at) { at.Frame.Position.X = x; });
	};
	const auto shown = [&](size_t part) {
		const auto row =
			std::ranges::find(list.Instances, world.Parts[part].Id, &scene::DrawInstance::Source);
		REQUIRE(row != list.Instances.end());
		return row->Frame.Position.X;
	};
	// The first movement has all of them looked at, as nobody listed any before.
	put(30, 8.0f);
	CHECK(placed(0.25f).Visited == PARTS);
	CHECK(shown(30) == 2.0f);
	// From then on the part, and the limbs, whose places nobody marks.
	put(31, 4.0f);
	CHECK(placed(0.5f).Visited == LIMBS + 2);
	CHECK(shown(30) == 4.0f);
	CHECK(shown(31) == 2.0f);
	// A tick goes by, and only one of them goes on.
	scene::CapturePreviousTransforms(world.Store);
	world.Store.ClearChanges();
	put(31, 8.0f);
	CHECK(placed(0.5f).Visited == LIMBS + 2);
	CHECK(shown(30) == 8.0f);
	CHECK(shown(31) == 6.0f);
	CHECK(placed(1.0f).Visited == 1);
	CHECK(shown(31) == 8.0f);
	// One that was written before the marks were cleared is not lost.
	put(40, 3.0f);
	world.Store.ClearChanges();
	CHECK(placed(1.0f).Changed == 1);
	CHECK(shown(40) == 3.0f);
	// A body that falls asleep in the tick that moved it last has no mark either.
	world.Store.Set(world.Parts[50], scene::Motion{});
	put(60, 1.0f);
	(void)placed(1.0f);
	world.Store.GetUnobserved<scene::Transform>(world.Parts[50])->Frame.Position.X = 5.0f;
	world.Store.Remove<scene::Motion>(world.Parts[50]);
	put(60, 2.0f);
	CHECK(placed(1.0f).Changed == 2);
	CHECK(shown(50) == 5.0f);
	// One that leaves the picture as another comes into it, which the count does not tell.
	world.Add(false);
	const ecs::Entity spare = world.Parts.back();
	(void)world.Collect(1.0f);
	world.Store.Remove<scene::Rendered>(spare);
	render::CollectInstances(world.Store);
	REQUIRE(list.Instances.size() == PARTS);
	put(60, 2.5f);
	render::CollectInstances(world.Store);
	world.Store.Remove<scene::Rendered>(world.Parts[70]);
	world.Store.Set(spare, scene::Rendered{});
	put(60, 3.0f);
	render::CollectInstances(world.Store);
	CHECK(std::ranges::count(list.Instances, spare.Id, &scene::DrawInstance::Source) == 1);
	CHECK(std::ranges::count(list.Instances, world.Parts[70].Id, &scene::DrawInstance::Source) == 0);
}

TEST_CASE(
	"bodies that wake and sleep among many have no list made again", "[render][presentation][draw-list]"
) {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	constexpr size_t PARTS = 3000;
	World world("draw-list-tables", PARTS, 5);
	World built("draw-list-tables-built", PARTS, 5);
	world.Write<scene::Visual>(11, [](scene::Visual &visual) { visual.Transparency = 1.0f; });
	built.Write<scene::Visual>(11, [](scene::Visual &visual) { visual.Transparency = 1.0f; });
	render::DrawList &list = world.Collect(1.0f);
	std::mt19937 random(20261231);
	for (int step = 1; step <= 40; step++) {
		// Each of them leaves the table it stood in and closes its gap with another row.
		for (int turned = 0; turned < 9; turned++) {
			const size_t part = random() % PARTS;
			for (World *each : {&world, &built}) {
				if (each->Store.Get<scene::Motion>(each->Parts[part]) == nullptr)
					each->Store.Set(each->Parts[part], scene::Motion{});
				else
					each->Store.Remove<scene::Motion>(each->Parts[part]);
			}
		}
		for (World *each : {&world, &built}) {
			scene::CapturePreviousTransforms(each->Store);
			for (size_t part = 0; part < PARTS; part += 2)
				each->Write<scene::Transform>(part, [&](scene::Transform &at) {
					at.Frame.Position.X = float(step) + float(part);
				});
		}
		const uint64_t made = list.RowsMade;
		world.Collect(0.5f);
		CHECK(list.RowsMade == made);
		CHECK(list.HasInterpolation);
		CHECK(list.Written.TellsLooks(list.RowsRevision));
		CHECK(list.Written.Moved);
		built.Store.SetResource(render::DrawList{});
		CheckSame(list, built.Collect(0.5f));
		world.Store.ClearChanges();
		built.Store.ClearChanges();
	}
}

TEST_CASE(
	"things that are not drawn come and go without a list made again", "[render][presentation][draw-list]"
) {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	constexpr size_t PARTS = 500;
	World world("draw-list-joins", PARTS);
	render::DrawList &list = world.Collect(1.0f);
	const auto made = [&] {
		const uint64_t before = list.RowsMade;
		world.Collect(1.0f);
		return list.RowsMade - before;
	};
	CHECK(made() == 0);
	// A part that stands nowhere in the world, with a row written in the same tick, whether
	// or not the tick cleared its marks before the picture.
	for (const bool cleared : {false, true}) {
		const uint64_t revision = list.RowsRevision;
		const ecs::Entity loose = scene::MakePart(world.Store, scene::PartDesc{});
		REQUIRE(loose != ecs::NULL_ENTITY);
		world.Store.Set(loose, scene::RenderEffects{});
		CHECK(made() == 0);
		CHECK(list.RowsRevision == revision);
		world.Store.DestroyInstance(loose);
		world.Write<scene::Visual>(3, [&](scene::Visual &visual) { visual.Tint.R = cleared ? 0.5f : 0.25f; });
		if (cleared) world.Store.ClearChanges();
		CHECK(made() == 1);
		CHECK(list.Written.Tells(list.RowsRevision));
		world.Store.ClearChanges();
		CHECK(made() == 0);
	}

	// A drawn thing that gains or loses such a component has its own row made again.
	world.Store.Set(world.Parts[9], scene::RenderEffects{});
	CHECK(made() == 1);
	world.Store.ClearChanges();
	CHECK(made() == 0);
	world.Store.Remove<scene::RenderEffects>(world.Parts[9]);
	CHECK(made() == 1);
	// So does one drawn thing that leaves in the tick in which another comes.
	world.Store.DestroyInstance(world.Parts[4]);
	const ecs::Entity other = scene::MakePart(world.Store, scene::PartDesc{});
	REQUIRE(world.Store.SetParent(other, world.Workspace));
	CHECK(made() == 1);
	CHECK(std::ranges::count(list.Instances, other.Id, &scene::DrawInstance::Source) == 1);
}

TEST_CASE("few rows that moved are named though all were looked at", "[render][presentation][draw-list]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	parallel::Jobs::Start(4);
	// So many limbs, which are looked at each time, that the walk over all rows is taken.
	constexpr size_t PARTS = 4000;
	World world("draw-list-named", PARTS, 2);
	world.Write<scene::Visual>(11, [](scene::Visual &visual) { visual.Transparency = 1.0f; });
	render::DrawList &list = world.Collect(1.0f);
	std::vector<scene::DrawInstance> before = list.Instances;
	for (const size_t moved :
		 {size_t{1}, size_t{40}, render::WrittenRows::MOST, render::WrittenRows::MOST + 1}) {
		INFO(moved << " moved");
		world.Store.ClearChanges();
		scene::CapturePreviousTransforms(world.Store);
		// The transparent one is none of them, as an even number is never 11.
		for (size_t part = 0; part < moved; part++)
			world.Write<scene::Transform>(part * 2, [&](scene::Transform &at) {
				at.Frame.Position.Y += 1.0f + float(moved);
			});
		const uint64_t placed = list.RowsPlaced;
		world.Collect(0.5f);
		REQUIRE(list.RowsPlaced - placed == PARTS);
		const bool fits = moved <= render::WrittenRows::MOST;
		CHECK(list.Written.Tells(list.RowsRevision) == fits);
		CHECK(list.Written.TellsLooks(list.RowsRevision));
		if (fits) {
			CHECK(list.Written.Listed().size() >= moved);
			for (const uint32_t row : list.Written.Listed())
				before[row] = list.Instances[row];
			CHECK(scene::SignatureOf(before) == scene::SignatureOf(list.Instances));
		}
		before = list.Instances;
	}
	parallel::Jobs::Stop();
}

TEST_CASE("only rows between two ticks count as blended", "[render][presentation][draw-list]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	parallel::Jobs::Start(4);
	constexpr size_t PARTS = 4000;
	World world("draw-list-blended", PARTS);
	world.Collect(1.0f);
	const auto blended = [&](float alpha) {
		(void)core::Metrics::Drain();
		world.Collect(alpha);
		double rows = 0.0;
		for (const auto &counter : core::Metrics::Drain())
			if (counter.Name == core::Name("presentation.rows.blended")) rows += counter.Value;
		return size_t(rows);
	};
	CHECK(blended(0.5f) == 0);

	// Few are looked up one at a time and many by a walk over all.
	for (const size_t moved : {size_t{3}, PARTS}) {
		INFO(moved << " moved");
		world.Store.ClearChanges();
		scene::CapturePreviousTransforms(world.Store);
		for (size_t part = 0; part < moved; part++)
			world.Write<scene::Transform>(part, [](scene::Transform &at) { at.Frame.Position.Y += 1.0f; });
		CHECK(blended(0.25f) == moved);
		// The same tick is blended again in each picture.
		CHECK(blended(0.75f) == moved);
		world.Store.ClearChanges();
		scene::CapturePreviousTransforms(world.Store);
		CHECK(blended(0.25f) == 0);
	}
	parallel::Jobs::Stop();
}

TEST_CASE("many rows take what their ancestors say of distance", "[render][presentation][draw-list]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	parallel::Jobs::Start(4);
	constexpr size_t PARTS = 3000;
	World world("draw-list-ancestors", PARTS, PARTS + 1);
	// Every third part stands under another one, and a few say something themselves.
	for (size_t part = 1; part < PARTS; part += 3)
		if (part % 100 != 2)
			REQUIRE(world.Store.SetParent(world.Parts[part], world.Parts[part / 100 * 100 + 2]));
	world.Store.Set(world.Workspace, scene::LODHider{500.0f});
	for (size_t part = 2; part < PARTS; part += 200)
		world.Store.Set(world.Parts[part], scene::LODHider{float(part)});
	const render::DrawList &list = world.Collect(1.0f);
	parallel::Jobs::Stop();
	REQUIRE(list.Instances.size() == PARTS);
	size_t own = 0;
	for (const scene::DrawInstance &row : list.Instances) {
		float expected = 0.0f;
		for (ecs::Entity at(row.Source); expected == 0.0f; at = world.Store.ParentOf(at))
			if (const auto *hider = world.Store.Get<scene::LODHider>(at)) expected = hider->Distance;
		REQUIRE(row.LodHideDistance == expected);
		own += expected != 500.0f ? 1 : 0;
	}
	CHECK(own > 400);
}

TEST_CASE("a list kept row by row is the one built from nothing", "[render][presentation][draw-list]") {
	scene::RegisterSceneClasses();
	render::RegisterPresentationComponents();
	// With so many limbs that all rows are placed, with so few that only some are, and with
	// more parts than a list can name.
	struct Scale {
		size_t LimbEach, Parts;
		int Steps;
	};
	const auto [limbEach, parts, steps] =
		GENERATE(Scale{4, 300, 2000}, Scale{150, 300, 2000}, Scale{150, 1600, 400});
	World kept("draw-list-kept", parts, limbEach);
	World built("draw-list-built", parts, limbEach);
	std::mt19937 random(20261227);
	std::vector<scene::DrawInstance> before;
	uint64_t beforeRevision = 0;
	size_t listed = 0, moved = 0, replaced = 0;
	const auto pick = [&random](size_t below) { return static_cast<size_t>(random() % below); };

	for (int step = 0; step < steps; step++) {
		const size_t edits = pick(40) == 0 ? 120 : pick(4);
		for (size_t edit = 0; edit < edits; edit++) {
			const size_t kind = pick(100);
			const size_t part = pick(kept.Parts.size());
			const float value = static_cast<float>(pick(1000)) / 1000.0f;
			for (World *world : {&kept, &built}) {
				if (kind < 25)
					world->Write<scene::Visual>(part, [&](scene::Visual &visual) { visual.Tint.G = value; });
				else if (kind < 28)
					world->Write<scene::Visual>(part, [&](scene::Visual &visual) {
						visual.Transparency = value < 0.5f ? 1.0f : value - 0.5f;
					});
				else if (kind < 30)
					world->Write<scene::LocalTransparency>(part, [&](scene::LocalTransparency &local) {
						local.Value = value < 0.5f ? 0.0f : 1.0f;
					});
				else if (kind < 40)
					world->Write<scene::Bounds>(part, [&](scene::Bounds &bounds) {
						bounds.HalfExtent.Y = value;
					});
				else if (kind < 50)
					world->Write<scene::SurfaceAppearance>(part, [&](scene::SurfaceAppearance &look) {
						look.AlphaCutoff = value;
					});
				else if (kind < 55)
					world->Write<scene::Tags>(part, [&](scene::Tags &tags) { tags.Mask = part; });
				else if (kind < 75)
					world->Write<scene::Transform>(part, [&](scene::Transform &at) {
						at.Frame.Position.X = value * 100.0f;
					});
				else if (kind < 80)
					world->Write<scene::PreviousTransform>(part, [&](scene::PreviousTransform &at) {
						at.Frame = world->Store.Get<scene::Transform>(world->Parts[part])->Frame;
					});
				else if (kind < 83)
					world->Write<scene::LocalReveal>(part, [&](scene::LocalReveal &reveal) {
						reveal.Share = value;
					});
				else if (kind < 86)
					REQUIRE(
						scene::CutTo(
							world->Store, world->Parts[part], core::CFrame(core::Vector3(value, 1.0f, 0.0f))
						)
					);
				else if (kind < 88)
					world->Write<scene::LODHider>(part, [&](scene::LODHider &hider) {
						hider.Distance = value * 50.0f;
					});
				else if (kind < 89) {
					// One that others stand under, and says something of distance or not any more.
					const ecs::Entity above = world->Parts[part % 5];
					if (value < 0.3f)
						world->Store.Remove<scene::LODHider>(above);
					else if (value < 0.6f)
						world->Store.Set(above, scene::LODHider{value * 90.0f});
					else if (part >= 5)
						(void)world->Store.SetParent(
							world->Parts[part], value < 0.9f ? above : world->Workspace
						);
				} else if (kind < 90)
					world->Write<scene::Visual>(part, [&](scene::Visual &visual) {
						visual.Visible = value < 0.5f;
					});
				else if (kind < 92)
					world->Write<scene::RenderEffects>(part, [&](scene::RenderEffects &effects) {
						effects.Count = static_cast<uint8_t>(value * 2.0f);
					});
				else if (kind < 94)
					world->Add(value < (limbEach == 4 ? 0.5f : 0.02f));
				else if (kind < 96) {
					world->Store.DestroyInstance(world->Parts[part]);
					world->Parts.erase(world->Parts.begin() + static_cast<std::ptrdiff_t>(part));
				} else if (kind < 97) {
					// Bodies, moved without a mark, are claimed all together after it.
					const ecs::Entity body = world->Parts[part];
					world->Store.Set(body, scene::Motion{});
					world->Store.GetUnobserved<scene::Transform>(body)->Frame.Position.Y = value * 9.0f;
					world->Store.MarkChangedWhere<scene::Transform, scene::Motion, scene::OutsideWorld>(
						[](ecs::Entity) { return true; }
					);
					if (value < 0.8f) world->Store.Remove<scene::Motion>(body);
				} else if (kind < 98) {
					scene::CapturePreviousTransforms(world->Store);
				} else
					world->Store.ClearChanges();
			}
		}
		// More that move than a list can name.
		if (pick(20) == 0)
			for (World *world : {&kept, &built})
				for (size_t part = 0; part < world->Parts.size(); part++)
					world->Write<scene::Transform>(part, [&](scene::Transform &at) {
						at.Frame.Position.Z += 1.0f;
					});
		const float alpha = static_cast<float>(pick(5)) / 4.0f;
		built.Store.ResourceMutable<render::DrawList>()->SourcesReady = false;
		const render::DrawList &full = built.Collect(alpha);
		INFO("step " << step);
		const render::DrawList &list = kept.Collect(alpha);
		CheckSame(list, full);

		// What says which rows were written has left none out.
		if (list.RowsRevision != beforeRevision && list.Written.TellsPlaces(list.RowsRevision)) {
			REQUIRE(list.Written.Had == before.size());
			if (list.Written.Replaced) {
				replaced++;
				REQUIRE_FALSE(list.Written.TellsLooks(list.RowsRevision));
				before.resize(list.Instances.size());
			} else
				for (size_t row = 0; row < before.size(); row++)
					REQUIRE(before[row].Source == list.Instances[row].Source);
			if (list.Written.Moved) {
				REQUIRE_FALSE(list.Written.Tells(list.RowsRevision));
				REQUIRE(before.size() == list.Instances.size());
				for (size_t row = 0; row < before.size(); row++)
					before[row].Frame = list.Instances[row].Frame;
				moved++;
			} else
				listed++;
			REQUIRE(list.Written.From == beforeRevision);
			REQUIRE(before.size() == list.Instances.size());
			for (const uint32_t row : list.Written.Listed())
				if (row < before.size()) before[row] = list.Instances[row];
			REQUIRE(
				std::memcmp(
					before.data(), list.Instances.data(), before.size() * sizeof(scene::DrawInstance)
				) == 0
			);
		}
		before = list.Instances;
		beforeRevision = list.RowsRevision;
	}
	CHECK(listed > size_t(steps) / 5);
	CHECK((moved > 5) == (parts > render::WrittenRows::MOST));
	CHECK(replaced > size_t(steps) / 14);
	const auto &work = *kept.Store.Resource<render::DrawList>();
	CHECK(work.RowsMade < built.Store.Resource<render::DrawList>()->RowsMade / 5);
}
