#include "../src/StreamedWorlds.hpp"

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

#include <catch2/catch_test_macros.hpp>

#include <cdn/LocalPublish.hpp>
#include <filesystem>
#include <string>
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
	const auto open = [&](const studio::ContentSources &content, std::string &document) {
		engine::world::Universe opened;
		game::GameInfo info;
		REQUIRE(game::LoadUniverse(opened, folder / "game.auniverse", info, error));
		if (!studio::RestoreStreamedWorlds(opened, opened.Worlds(), content, error)) return false;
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
	std::filesystem::remove_all(folder);
}
