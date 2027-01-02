// Cutting a world into cell bundles: what is in one, that its bytes depend on
// its own contents only, and that a partitioned world file keeps the rest.

#include "CellWorld.hpp"

#include <engine/assets/CellBundle.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/game/Game.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>

TEST_SUITE_ID("engine.game.cellbake")
TEST_DEPENDS("engine.game.roundtrip")

using namespace engine;
using namespace engine::game;
using celltest::CellWorld;
using core::Name;
using core::Vector3;
using ecs::Entity;
using ecs::NULL_ENTITY;

TEST_CASE("an authored name survives its neighbours and finds its instance again", "[game][streaming]") {
	CellWorld town;
	const Entity folder = town.Make("Folder", "a/b#c@d%", town.Workspace);
	const Entity first = town.Part("House", folder, {5, 5, 5});
	const Entity second = town.Part("House", folder, {6, 5, 5});
	const Entity away = town.Part("House", folder, {55, 5, 5});
	const Entity inner = town.Make("Folder", "Door", second);
	const Entity kept = town.Make("Folder", "House", folder);
	scene::AssignCells(town.World);

	const AuthoredNames names(town.World);
	CHECK(names.Of(first) == "Workspace/a%2Fb%23c%40d%25/House@0,0,0");
	CHECK(names.Of(second) == "Workspace/a%2Fb%23c%40d%25/House@0,0,0#2");
	CHECK(names.Of(away) == "Workspace/a%2Fb%23c%40d%25/House@5,0,0");
	CHECK(names.Of(inner) == "Workspace/a%2Fb%23c%40d%25/House@0,0,0#2/Door");
	// Its streamed namesakes are gone in a partitioned world, so they are not
	// counted.
	CHECK(names.Of(kept) == "Workspace/a%2Fb%23c%40d%25/House");
	for (const Entity instance : {first, second, away, inner, kept, town.Workspace})
		CHECK(FindAuthored(town.World, names.Of(instance)) == instance);
	for (const char *missing :
		 {"",
		  "Workspace/Nobody",
		  "Workspace//",
		  "Workspace/a%2Fb%23c%40d%25/House@0,0,0#3",
		  "Workspace/a%2Fb%23c%40d%25/House@0,0,0#1",
		  "Workspace/a%2Fb%23c%40d%25/House@0,0,0#x"})
		CHECK(FindAuthored(town.World, missing) == NULL_ENTITY);
}

TEST_CASE("a bake writes one canonical bundle for each cell", "[game][streaming]") {
	CellWorld town;
	town.Populate();
	CellBakeReport baked;
	std::string error;
	REQUIRE(BakeCells(town.World, "Town", nullptr, baked, error));
	REQUIRE(baked.Cells.size() == 3);
	CHECK(baked.Instances == 7);

	const auto bundle = [&](size_t index) {
		assets::CellBundle read;
		REQUIRE(assets::CellBundle::Read(baked.Cells[index].Bytes, read) == assets::CellBundleStatus::Ok);
		return read;
	};
	// Name order puts the negative cell first.
	const assets::CellBundle west = bundle(0);
	CHECK(west.Cell == "Town/cell/-1/0/0");
	CHECK(baked.Cells[0].Content == assets::BakedCellName("Town", {-1, 0, 0}, baked.Cells[0].Root));
	REQUIRE(west.References.size() == 1);
	CHECK(west.References[0].Property == "Value");
	CHECK(west.References[0].Target == "Workspace/Near@0,0,0");
	const assets::CellBundle middle = bundle(1);
	REQUIRE(middle.Roots.size() == 2);
	CHECK(middle.Roots[0].Parent == "Workspace");
	REQUIRE(middle.Anchors.size() == 1);
	CHECK(middle.Anchors[0].Name == "Workspace/Near@0,0,0");
	const assets::CellBundle wide = bundle(2);
	CHECK(wide.Roots[0].CoverageMaximum[0] > wide.Roots[0].CoverageMinimum[0]);
	REQUIRE(wide.Assets.size() == 1);
	CHECK(wide.Assets[0].Name == "props/rock.amesh");
	CHECK(wide.Assets[0].Class == assets::CellDependencyClass::Simulation);

	// The row records it, and a second bake of the same world writes nothing.
	const auto &row = *town.World.Get<scene::StreamingCellDeclaration>(baked.Cells[1].Row);
	CHECK(row.IsBaked());
	CHECK(row.Root == assets::Hasher::Of(baked.Cells[1].Bytes).Digest);
	const uint64_t version = scene::StreamingDeclarationVersion(town.World);
	CellBakeReport again;
	REQUIRE(BakeCells(town.World, "Town", nullptr, again, error));
	CHECK(scene::StreamingDeclarationVersion(town.World) == version);

	// An edit in one cell changes that bundle and no other.
	REQUIRE(town.Set(town.Near, "Transparency", 0.5f));
	REQUIRE(BakeCells(town.World, "Town", nullptr, again, error));
	CHECK(again.Cells[0].Root == baked.Cells[0].Root);
	CHECK(again.Cells[1].Root != baked.Cells[1].Root);
	CHECK(again.Cells[2].Root == baked.Cells[2].Root);

	// Scenery only where the cell is presentation only, and all or nothing.
	REQUIRE(town.Set(baked.Cells[2].Row, "Policy", Name("PresentationOnly")));
	const auto before = town.World.Get<scene::StreamingCellDeclaration>(baked.Cells[1].Row)->Root;
	REQUIRE(town.Set(town.Near, "Transparency", 0.75f));
	CHECK_FALSE(BakeCells(town.World, "Town", nullptr, again, error));
	CHECK(error.find("Town/cell/2/0/0") != std::string::npos);
	CHECK(error.find("PresentationOnly") != std::string::npos);
	CHECK(town.World.Get<scene::StreamingCellDeclaration>(baked.Cells[1].Row)->Root == before);
}

TEST_CASE("a bake done a cell at a time is the same bake, and tells every refusal", "[game][streaming]") {
	CellWorld town;
	town.Populate();
	std::string error;
	CellBakeReport whole;
	REQUIRE(BakeCells(town.World, "Town", nullptr, whole, error));
	for (const BakedCell &cell : whole.Cells)
		CHECK(cell.Before == assets::ContentHash{});
	const auto rootOf = [&](size_t index) {
		return town.World.Get<scene::StreamingCellDeclaration>(whole.Cells[index].Row)->Root;
	};

	// One edited cell, and its row keeps the old root until the last is done.
	REQUIRE(town.Set(town.Near, "Transparency", 0.5f));
	{
		CellBaker baker(town.World, "Town");
		CHECK(baker.Refusal().empty());
		REQUIRE(baker.Total() == 3);
		for (size_t done = 0; done < baker.Total(); done++) {
			CHECK(baker.Done() == done);
			CHECK_FALSE(baker.Finish(town.World, error));
			baker.Advance(town.World, 1);
		}
		CHECK(rootOf(1) == whole.Cells[1].Root.Digest);
		REQUIRE(baker.Finish(town.World, error));
		const CellBakeReport sliced = baker.Take();
		REQUIRE(sliced.Cells.size() == 3);
		for (size_t at = 0; at < 3; at++) {
			CHECK(sliced.Cells[at].Before == whole.Cells[at].Root);
			CHECK((sliced.Cells[at].Root == whole.Cells[at].Root) == (at != 1));
			CHECK(rootOf(at) == sliced.Cells[at].Root.Digest);
		}
		CellBakeReport again;
		REQUIRE(BakeCells(town.World, "Town", nullptr, again, error));
		for (size_t at = 0; at < 3; at++)
			CHECK(again.Cells[at].Bytes == sliced.Cells[at].Bytes);
	}

	// Two cells refused: both are told, the third is baked, and no row changes.
	const auto kept = rootOf(1);
	REQUIRE(town.Set(town.Near, "Transparency", 0.75f));
	for (const size_t at : {size_t{0}, size_t{2}})
		REQUIRE(town.Set(whole.Cells[at].Row, "Policy", Name("PresentationOnly")));
	CellBakeReport refused;
	CHECK_FALSE(BakeCells(town.World, "Town", nullptr, refused, error));
	REQUIRE(refused.Refused.size() == 2);
	CHECK(refused.Refused[0].Row == whole.Cells[0].Row);
	CHECK(refused.Refused[0].Coordinate == world::CellCoordinate{-1, 0, 0});
	CHECK(refused.Refused[1].Why.find("Town/cell/2/0/0") != std::string::npos);
	CHECK(error == refused.Refused[0].Why);
	REQUIRE(refused.Cells.size() == 1);
	CHECK(refused.Cells[0].Row == whole.Cells[1].Row);
	CHECK(rootOf(1) == kept);

	// A root that went while the bake ran is a refusal and no crash.
	CellBaker late(town.World, "Town");
	town.World.Destroy(town.Near);
	late.Advance(town.World, late.Total());
	CHECK(late.Report().Refused.size() == 3);
	CHECK_FALSE(late.Finish(town.World, error));
}

TEST_CASE("a bake does not change the world it reads", "[game][streaming]") {
	world::Universe universe;
	const world::WorldId id = universe.Create({.Name = Name("Town")});
	std::string before, after, error;
	universe.Enter(id, [&](ecs::Store &store) {
		CellWorld::Fill(store);
		scene::DeclareCells(store);
	});
	before = WriteWorldDocument(universe, id, error);
	universe.Enter(id, [&](ecs::Store &store) {
		CellBakeReport baked;
		REQUIRE(BakeCells(store, "Town", nullptr, baked, error));
		// Take the names back off, and what is left is what was there.
		for (const BakedCell &cell : baked.Cells) {
			auto row = *store.Get<scene::StreamingCellDeclaration>(cell.Row);
			row.Bundle = {};
			row.Root = {};
			store.Set(cell.Row, row);
		}
	});
	after = WriteWorldDocument(universe, id, error);
	CHECK(before == after);
}

TEST_CASE("a partitioned world file leaves its cells in bundles", "[game][streaming]") {
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "atomic-cellbake";
	std::filesystem::remove_all(folder);
	world::Universe universe;
	const world::WorldId id = universe.Create({.Name = Name("Town")});
	universe.Enter(id, [](ecs::Store &store) { CellWorld::Fill(store); });
	std::string error;
	UniverseFileOptions options;
	options.BakedCells = folder / "baked";
	REQUIRE(SaveUniverse(universe, Name("Game"), {}, folder / "game.auniverse", options, error));
	const auto files = [&] {
		std::set<std::filesystem::path> found;
		for (const auto &entry : std::filesystem::directory_iterator(folder / "baked/cells/Town"))
			found.insert(entry.path());
		return found;
	};
	const auto first = files();
	CHECK(first.size() == 3);
	// Saving again writes the same three names.
	REQUIRE(SaveUniverse(universe, Name("Game"), {}, folder / "game.auniverse", options, error));
	CHECK(files() == first);

	// Another game in the same store has a world of the same name, with one cell
	// changed. Its bundles stand beside the first game's.
	world::Universe other;
	const world::WorldId elsewhere = other.Create({.Name = Name("Town")});
	other.Enter(elsewhere, [](ecs::Store &store) {
		CellWorld::Fill(store);
		const Entity rock = store.FindFirstChild(scene::WorkspaceOf(store), "Rock");
		const float clear = 0.5f;
		REQUIRE(store.SetProperty(rock, Name("Transparency"), &clear, sizeof(clear)));
	});
	REQUIRE(SaveUniverse(other, Name("Game"), {}, folder / "other/game.auniverse", options, error));
	const auto both = files();
	CHECK(both.size() == 4);
	CHECK(std::ranges::includes(both, first));
	// What each saved game names is there.
	for (const char *saved : {"game.auniverse", "other/game.auniverse"}) {
		world::Universe read;
		GameInfo about;
		REQUIRE(LoadUniverse(read, folder / saved, about, error));
		read.Enter(read.Find(Name("Town")), [&](ecs::Store &store) {
			size_t named = 0;
			store.Each<const scene::StreamingCellDeclaration>(
				[&](Entity, const scene::StreamingCellDeclaration &cell) {
					if (!cell.Bundle.IsValid()) return;
					++named;
					CHECK(std::filesystem::exists(folder / "baked" / cell.Bundle.Text()));
				}
			);
			CHECK(named == 3);
		});
	}

	world::Universe loaded;
	GameInfo info;
	REQUIRE(LoadUniverse(loaded, folder / "game.auniverse", info, error));
	const world::WorldId town = loaded.Find(Name("Town"));
	std::string again;
	loaded.Enter(town, [&](ecs::Store &store) {
		const auto *partition = store.Resource<CellPartition>();
		REQUIRE(partition != nullptr);
		REQUIRE(partition->References.size() == 1);
		CHECK(partition->References[0].Target == "Workspace/Near@0,0,0");
		CHECK(store.InstanceNameOf(partition->References[0].Holder) == Name("Pointer"));
		size_t parts = 0;
		store.Each<const scene::CellMember>([&](Entity, const scene::CellMember &) { parts++; });
		CHECK(parts == 0);
		CHECK(FindAuthored(store, "Workspace/Global/Sun") != NULL_ENTITY);
		CellBakeReport baked;
		CHECK_FALSE(BakeCells(store, "Town", nullptr, baked, error));
		scene::StreamingIndex index;
		scene::BuildStreamingIndex(store, index);
		CHECK(index.Rows.size() == 3);
	});
	// Saving a world whose cells never loaded keeps saying so.
	again = WriteWorldDocument(loaded, town, error);
	CHECK(
		again == WriteWorldDocument(universe, id, error, nullptr, std::numeric_limits<size_t>::max(), true)
	);
	CHECK(again.find("format=\"4\"") != std::string::npos);
	world::Universe third;
	CHECK(ReadWorldDocument(third, again, {}, error).IsValid());
	std::string broken = again;
	broken.replace(broken.rfind("<Reference item=\"") + 17, 1, "x");
	world::Universe fourth;
	CHECK_FALSE(ReadWorldDocument(fourth, broken, {}, error).IsValid());
	std::filesystem::remove_all(folder);
}
