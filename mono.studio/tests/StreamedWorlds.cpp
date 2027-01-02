#include "../src/StreamedWorlds.hpp"

#include "../src/StreamingCells.hpp"

#include <engine/assets/LocalStore.hpp>
#include <engine/assets/Signature.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CellBake.hpp>
#include <engine/game/Game.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Suite.hpp>
#include <engine/world/Universe.hpp>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cdn/LocalPublish.hpp>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <vector>

TEST_SUITE_ID("studio.streamedworlds")

using engine::core::Name;
using engine::core::Vector3;
using engine::ecs::Entity;
using engine::ecs::Store;

namespace {
	// A street of houses with one cell each.
	void BuildStreet(Store &store, int houses) {
		const Entity workspace = engine::scene::InstallServices(store);
		const Entity service = engine::scene::WorldStreamingServiceOf(store);
		const bool on = true;
		const Vector3 size{10.0f, 10.0f, 10.0f};
		REQUIRE(store.SetProperty(service, Name("CellSize"), &size, sizeof(size)));
		REQUIRE(store.SetProperty(service, Name("Enabled"), &on, sizeof(on)));
		for (int house = 0; house < houses; house++) {
			const Entity part = store.CreateInstance(
				engine::ecs::Classes::Find(Name("Part")), "House" + std::to_string(house)
			);
			REQUIRE(store.SetParent(part, workspace));
			store.GetMutable<engine::scene::Transform>(part)->Frame.Position = {
				5.0f + 10.0f * static_cast<float>(house), 5.0f, 5.0f
			};
		}
	}
}

TEST_CASE(
	"the editor publishes a streamed world's cells and opens the whole world again", "[studio][streaming]"
) {
	namespace game = engine::game;
	game::RegisterGameClasses();
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "atomic-studio-cells";
	std::filesystem::remove_all(folder);
	const engine::assets::LocalPaths paths = engine::assets::LocalPathsUnder(folder / "store");
	REQUIRE(engine::assets::EnsureLocalStore(paths));

	engine::world::Universe universe;
	const auto town = universe.Create({.Name = Name("Town")});
	const auto plain = universe.Create({.Name = Name("Plain")});
	REQUIRE(universe.Enter(town, [](Store &store) {
		BuildStreet(store, 4);
	}) == engine::world::WorldStatus::Ok);
	(void)universe.Enter(plain, [](Store &store) { (void)engine::scene::InstallServices(store); });
	size_t cells = 0;
	std::string error;
	REQUIRE(studio::BakeStreamedWorlds(universe, paths.Baked, cells, error));
	CHECK(cells == 4);
	CHECK(std::filesystem::exists(paths.Baked / "cells/Town"));
	CHECK_FALSE(std::filesystem::exists(paths.Baked / "cells/Plain"));

	const auto signing = engine::assets::SigningKey::FromSeed(std::vector<std::byte>(32, std::byte{7}));
	REQUIRE(signing.has_value());
	REQUIRE(cdn::PublishLocal(paths, *signing, 1).has_value());
	const std::string whole = game::WriteWorldDocument(universe, town, error);

	// What an export that leaves the cells out wrote.
	game::UniverseFileOptions options;
	options.BakedCells = paths.Baked;
	REQUIRE(game::SaveUniverse(universe, Name("Game"), {}, folder / "game.auniverse", options, error));
	const auto open = [&](const studio::ContentSources &content,
						  std::string &document,
						  studio::FetchedCells *fetched = nullptr) {
		engine::world::Universe opened;
		game::GameInfo info;
		REQUIRE(game::LoadUniverse(opened, folder / "game.auniverse", info, error));
		if (!studio::RestoreStreamedWorlds(opened, opened.Worlds(), content, error, fetched)) return false;
		document = game::WriteWorldDocument(opened, opened.Find(Name("Town")), error);
		return true;
	};
	studio::ContentSources content;
	std::string document;
	CHECK_FALSE(open(content, document));
	CHECK(error.find("Town") != std::string::npos);
	content.SetUniverseContent(paths.Processed, {}, signing->Public().ToHex());
	REQUIRE(open(content, document));
	CHECK(document == whole);

	// The same from bundles a worker waited for, which says how far it is and can
	// be told to give up. The sources are gone by the time the world is filled.
	{
		engine::world::Universe opened;
		game::GameInfo info;
		REQUIRE(game::LoadUniverse(opened, folder / "game.auniverse", info, error));
		const auto names = studio::MissingCellBundles(opened, opened.Worlds());
		REQUIRE(names.size() == 4);
		CHECK(studio::MissingCellBundles(universe, universe.Worlds()).empty());
		std::vector<float> in;
		const auto fetch = [&](const studio::ContentSources &from, studio::FetchedCells &out, float until) {
			in.clear();
			bool fetched = false;
			std::thread worker([&] {
				fetched = studio::FetchCellBundles(
					names,
					from,
					[&](float fraction) {
						in.push_back(fraction);
						return fraction < until;
					},
					out
				);
			});
			worker.join();
			return fetched;
		};
		studio::FetchedCells cellsHere;
		CHECK_FALSE(fetch(content, cellsHere, 0.0f));
		REQUIRE(fetch(content, cellsHere, 2.0f));
		CHECK(std::ranges::is_sorted(in));
		CHECK(in.front() == 0.0f);
		CHECK(in.back() == 1.0f);
		CHECK(cellsHere.Bundles.size() == 4);
		std::string filled;
		REQUIRE(open({}, filled, &cellsHere));
		CHECK(filled == whole);
		CHECK(cellsHere.Bundles.empty());
		// Nobody to ask is no failure here: opening says which cell is missing.
		REQUIRE(fetch({}, cellsHere, 2.0f));
		CHECK_FALSE(open({}, filled, &cellsHere));
	}

	// An import of the world alone fills it where it is prepared, and says how
	// far it is. A cancel ends the wait.
	REQUIRE(game::ExportWorld(universe, town, folder / "whole.aworld", error));
	{
		engine::world::Universe opened;
		game::GameInfo info;
		REQUIRE(game::LoadUniverse(opened, folder / "game.auniverse", info, error));
		REQUIRE(game::ExportWorld(opened, opened.Find(Name("Town")), folder / "cut.aworld", error));
	}
	game::PreparedWorldImport prepared;
	std::vector<float> cellsIn;
	const auto import = [&](const studio::ContentSources &from, bool go) {
		return game::PrepareWorldImport(
			folder / "cut.aworld",
			prepared,
			error,
			[&](game::WorldImportPhase phase, float fraction) {
				if (phase == game::WorldImportPhase::Cells) cellsIn.push_back(fraction);
			},
			[&](Store &store, std::string_view place, const auto &progress, std::string &why) {
				return studio::FillStreamedWorld(
					store,
					place,
					from,
					[&](float fraction) {
						progress(fraction);
						return go;
					},
					why
				);
			}
		);
	};
	REQUIRE(import(content, true));
	CHECK(cellsIn.size() >= 5);
	CHECK(std::ranges::is_sorted(cellsIn));
	CHECK(cellsIn.back() == 1.0f);
	engine::world::Universe imported;
	const auto copy = game::CommitWorldImport(imported, prepared, Name{}, error);
	REQUIRE(copy.IsValid());
	CHECK(game::WriteWorldDocument(imported, copy, error) == whole);
	CHECK_FALSE(import(content, false));
	CHECK(error == "cancelled");
	std::filesystem::remove_all(folder);
}

TEST_CASE("a rebake keeps the last good bundles until every cell can be baked", "[studio][streaming]") {
	namespace game = engine::game;
	using engine::scene::StreamingCellDeclaration;
	using engine::world::CellCoordinate;
	using studio::CellBakeState;
	using studio::WorldBakeStep;
	game::RegisterGameClasses();
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "atomic-studio-rebake";
	std::filesystem::remove_all(folder);
	Store store("Town");
	BuildStreet(store, 4);
	(void)engine::scene::DeclareCells(store);
	std::string error;
	uint64_t history = 1;
	std::map<CellCoordinate, studio::CellBakeNote> notes;
	// No time at all, so it goes a cell at a step.
	const auto bake = [&](bool writes) {
		studio::WorldBake job = studio::BeginWorldBake(store, "Town", history, writes);
		WorldBakeStep step = WorldBakeStep::Working;
		size_t steps = 0;
		while (step == WorldBakeStep::Working) {
			step = studio::StepWorldBake(job, store, history, folder, 0.0, error);
			steps++;
		}
		CHECK(steps == job.Baker->Total());
		notes = studio::CompareBake(store, job.Baker->Report());
		return step;
	};
	const auto row = [&](int x) {
		Entity found;
		store.Each<const StreamingCellDeclaration>([&](Entity at, const StreamingCellDeclaration &cell) {
			if (cell.Coordinate == CellCoordinate{x, 0, 0}) found = at;
		});
		REQUIRE(found != engine::ecs::NULL_ENTITY);
		return found;
	};
	const auto roots = [&] {
		std::vector<std::array<uint8_t, 32>> out;
		for (int x = 0; x < 4; x++)
			out.push_back(store.Get<StreamingCellDeclaration>(row(x))->Root);
		return out;
	};
	const auto fileOf = [&](int x) {
		const Name &named = store.Get<StreamingCellDeclaration>(row(x))->Bundle;
		if (!named.IsValid()) return std::string{};
		std::ifstream file(folder / named.Text(), std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(file), {});
	};
	const auto states = [&] {
		std::vector<CellBakeState> out;
		for (int x = 0; x < 4; x++)
			out.push_back(notes.at({x, 0, 0}).State);
		return out;
	};

	// A comparison writes nothing, and a bake writes all.
	using enum CellBakeState;
	CHECK(bake(false) == WorldBakeStep::Done);
	CHECK(states() == std::vector{New, New, New, New});
	CHECK_FALSE(std::filesystem::exists(folder / "cells"));
	REQUIRE(bake(true) == WorldBakeStep::Done);
	const auto good = roots();
	const std::string goodFile = fileOf(1);
	const std::filesystem::path goodPath =
		folder / store.Get<StreamingCellDeclaration>(row(1))->Bundle.Text();
	REQUIRE_FALSE(goodFile.empty());

	// One house is edited, one goes, and one cell may only hold scenery.
	const float clear = 0.5f;
	const auto house = [&](const char *name) {
		return store.FindFirstChild(engine::scene::WorkspaceOf(store), name);
	};
	REQUIRE(store.SetProperty(house("House1"), Name("Transparency"), &clear, sizeof(clear)));
	store.Destroy(house("House2"));
	store.GetMutable<StreamingCellDeclaration>(row(3))->Policy = engine::world::CellPolicy::PresentationOnly;
	CHECK(bake(true) == WorldBakeStep::Failed);
	CHECK(error.find("Town/cell/3/0/0") != std::string::npos);
	CHECK(states() == std::vector{Same, Edited, Emptied, Refused});
	CHECK(notes.at({3, 0, 0}).Why == error);
	CHECK(roots() == good);
	CHECK(fileOf(1) == goodFile);

	// Put right, the bake goes through.
	store.GetMutable<StreamingCellDeclaration>(row(3))->Policy = engine::world::CellPolicy::Streamed;
	REQUIRE(bake(true) == WorldBakeStep::Done);
	CHECK(roots()[0] == good[0]);
	CHECK(roots()[1] != good[1]);
	CHECK(roots()[2] == std::array<uint8_t, 32>{});
	CHECK(fileOf(1) != goodFile);
	// Undo and the last save still name the one before.
	CHECK(std::filesystem::exists(goodPath));
	CHECK(fileOf(2).empty());

	// An edit while it runs ends it.
	studio::WorldBake late = studio::BeginWorldBake(store, "Town", history, true);
	CHECK(studio::StepWorldBake(late, store, history, folder, 0.0, error) == WorldBakeStep::Working);
	CHECK(studio::StepWorldBake(late, store, history + 1, folder, 0.0, error) == WorldBakeStep::Failed);
	CHECK(error.find("edited") != std::string::npos);
	std::filesystem::remove_all(folder);
}
