// What following wormholes costs a step that asks which cells are wanted.
//
// Rooms stand five hundred metres apart, each with some mouths around its middle
// that lead into the next ones, so behind every mouth are as many again and a
// line of sight never runs out. A camera stands in one room and looks at all of
// them. The first rows grow what is in view, up to what the bounds on depth and
// on far sides cut off, and the last ones grow the world and not the view.
//
// The `detail` lines say what following came to and how many cells of 32 m it
// asks for, beside the cells the camera would want without a mouth.

#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/portals/Wormhole.hpp>
#include <engine/scene/streaming/PortalInterest.hpp>
#include <engine/scene/streaming/WorldStreaming.hpp>
#include <engine/testing/Bench.hpp>
#include <engine/world/CellDemand.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.bench.portalinterest")

namespace portal_interest_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;
	using testing::Consume;

	constexpr float APART = 500.0f;
	constexpr float CELL = 32.0f;
	constexpr int LOOKS = 64;

	[[noreturn]] void Refuse(const char *why) {
		std::cerr << "portal interest bench: " << why << '\n';
		std::abort();
	}

	struct Rooms {
		ecs::Store World{"Rooms"};
		scene::StreamingSettings Settings;
		std::vector<world::InterestSource> Sources;

		Rooms(int rooms, int mouths) {
			scene::RegisterSceneClasses();
			const Entity workspace = scene::InstallServices(World);
			Settings.CellSize = {CELL, CELL, CELL};
			Settings.StreamingRange = 160.0f;
			const auto make = [&](const std::string &name, Vector3 at) {
				const Entity mouth = World.CreateInstance(ecs::Classes::Find(Name("Wormhole")), name);
				if (!World.SetParent(mouth, workspace)) Refuse("no mouth");
				World.Set(mouth, scene::Transform{core::CFrame{at}});
				World.GetMutable<scene::Wormhole>(mouth)->Size = {3.0f, 3.0f, 3.0f};
				return mouth;
			};
			for (int room = 0; room < rooms; room++)
				for (int index = 0; index < mouths; index++) {
					const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(index) /
										static_cast<float>(mouths);
					// A far side a little off the middle of its room, so no two are at
					// the same place.
					const int far = (room + 1 + index) % rooms;
					const std::string name = std::to_string(room) + "/" + std::to_string(index);
					const Entity near = make(
						"In" + name,
						{static_cast<float>(room) * APART + std::cos(angle) * 20.0f,
						 4.0f,
						 std::sin(angle) * 20.0f}
					);
					World.GetMutable<scene::Wormhole>(near)->Destination = make(
						"Out" + name,
						{static_cast<float>(far) * APART + static_cast<float>(index), 40.0f, 0.0f}
					);
				}
			if (World.Query<const scene::Wormhole>().Count() != static_cast<size_t>(rooms * mouths) * 2)
				Refuse("the wrong number of mouths");
		}

		static world::InterestSource Eye() {
			world::InterestSource eye;
			eye.Name = Name("camera");
			eye.Kind = world::InterestKind::Camera;
			eye.Position = {0.0f, 4.0f, 0.0f};
			eye.NearRange = 32.0f;
			eye.EnterRange = 160.0f;
			eye.LeaveRange = 200.0f;
			return eye;
		}

		scene::PortalClosure Look() {
			scene::PortalClosure closure;
			Sources.assign(1, Eye());
			scene::AppendPortalInterest(World, Settings, 0, Sources, &closure);
			return closure;
		}

		// How many cells some sources want, of a floor of them under every room.
		size_t CellsWanted(const std::vector<world::InterestSource> &sources) const {
			std::vector<world::CellCoordinate> floor;
			for (int32_t x = -8; x < 256; x++)
				for (int32_t y = 0; y < 2; y++)
					for (int32_t z = -8; z < 8; z++)
						floor.push_back({x, y, z});
			std::vector<world::DeclaredCell> cells;
			for (const world::CellCoordinate &cell : floor)
				cells.push_back({.Coordinate = cell});
			world::CellIndex index;
			if (!index.Build(floor)) Refuse("no floor");
			world::CellDemandResolver resolver;
			std::vector<world::CellDemand> wanted;
			(void)resolver.Resolve(
				world::CellGrid{Settings.CellSize}, index, cells, sources, {}, {}, 0, wanted
			);
			return wanted.size();
		}
	};

	void Follow(int rooms, int mouths) {
		static std::map<std::pair<int, int>, std::unique_ptr<Rooms>> kept;
		std::unique_ptr<Rooms> &world = kept[{rooms, mouths}];
		if (world == nullptr) {
			if (kept.size() == 1 && std::atexit([] { kept.clear(); }) != 0) Refuse("no exit handler");
			world = std::make_unique<Rooms>(rooms, mouths);
			const scene::PortalClosure closure = world->Look();
			std::cout << "detail\tportal-interest\trooms=" << rooms << "\tmouths_in_view=" << mouths
					  << "\tmouths=" << rooms * mouths * 2 << "\tfar_sides=" << closure.Views
					  << "\tdeepest=" << closure.Deepest << "\tcut_off=" << closure.Clipped
					  << "\tcells_without=" << world->CellsWanted({Rooms::Eye()})
					  << "\tcells_with=" << world->CellsWanted(world->Sources) << '\n';
		}
		uint32_t views = 0;
		for (int look = 0; look < LOOKS; look++)
			views += world->Look().Views;
		Consume(views);
	}
}

using namespace portal_interest_bench;

BENCH("AppendPortalInterest · no mouth", LOOKS) {
	Follow(16, 0);
}
BENCH("AppendPortalInterest · 1 mouth in view · 32 in the world", LOOKS) {
	Follow(16, 1);
}
BENCH("AppendPortalInterest · 2 mouths in view · 64 in the world", LOOKS) {
	Follow(16, 2);
}
BENCH("AppendPortalInterest · 4 mouths in view · 128 in the world", LOOKS) {
	Follow(16, 4);
}
BENCH("AppendPortalInterest · 16 mouths in view · 512 in the world", LOOKS) {
	Follow(16, 16);
}
BENCH("AppendPortalInterest · 4 mouths in view · 512 in the world", LOOKS) {
	Follow(64, 4);
}
BENCH("AppendPortalInterest · 4 mouths in view · 2,048 in the world", LOOKS) {
	Follow(256, 4);
}
BENCH("AppendPortalInterest · 4 mouths in view · 8,192 in the world", LOOKS) {
	Follow(1'024, 4);
}
