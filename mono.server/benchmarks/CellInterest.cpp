// What choosing the cells of eight players costs a server as its world grows.
//
// Cells of 64 m with one house of fifteen walls and its model in each, over
// 3,969, 15,625 and 62,500 cells: 63 thousand, 250 thousand and a million
// instances. What is near the players is the same in all three, so a row that
// grows with the world is paying for what is far away.

#include "../src/CellInterest.hpp"

#include <engine/core/Bytes.hpp>
#include <engine/core/Name.hpp>
#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Instance.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/characters/Characters.hpp>
#include <engine/testing/Bench.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("server.bench.cellinterest")

namespace cellinterest_bench {
	using namespace engine;
	using core::Name;
	using core::Vector3;
	using ecs::Entity;

	constexpr float CELL = 64.0f;
	constexpr int WALLS = 15;
	constexpr size_t PLAYERS = 8;
	constexpr int LOOKS = 8;

	[[noreturn]] void Refuse(const std::string &why) {
		std::cerr << "cell interest bench: " << why << '\n';
		std::abort();
	}

	// `Side` by `Side` cells with the players in the middle of them.
	template <int Side> struct Wide {
		ecs::Store Store{"Wide"};
		std::array<server::CellViewer, PLAYERS> Viewers;
		std::array<Entity, PLAYERS> Roots;
		std::vector<Entity> Houses;
		Entity Region;
		server::CellInterest Cells;
		uint64_t Steps = 0;

		Wide() {
			scene::RegisterSceneClasses();
			const Entity workspace = scene::InstallServices(Store);
			const Entity service = scene::WorldStreamingServiceOf(Store);
			auto &settings = *Store.GetMutable<scene::StreamingSettings>(service);
			settings.Enabled = true;
			settings.CellSize = {CELL, CELL, CELL};
			settings.NearRange = 32.0f;
			settings.StreamingRange = 128.0f;
			settings.LeaveRange = 192.0f;
			for (int x = 0; x < Side; x++)
				for (int z = 0; z < Side; z++) {
					const Vector3 middle{
						(static_cast<float>(x) + 0.5f) * CELL, 4.0f, (static_cast<float>(z) + 0.5f) * CELL
					};
					const Entity house = Make("Model", workspace, middle);
					Houses.push_back(house);
					for (int wall = 0; wall < WALLS; wall++)
						(void)Make(
							"Part", house, middle + Vector3{static_cast<float>(wall % 4) * 2.0f, 0, 0}
						);
				}
			const float half = static_cast<float>(Side) * CELL * 0.5f;
			Region = Make("StreamingRegion", workspace, {half, 40.0f, half});
			const bool group = true;
			if (!Store.SetProperty(Region, Name("Group"), &group, sizeof(group))) Refuse("no group");
			(void)scene::DeclareCells(Store);
			for (size_t at = 0; at < PLAYERS; at++) {
				const Entity player = scene::AddPlayer(Store, "Player" + std::to_string(at));
				const Entity body = scene::LoadCharacter(
					Store, player, core::CFrame{Vector3{half + static_cast<float>(at) * CELL, 4.0f, half}}
				);
				if (body == ecs::NULL_ENTITY) Refuse("no character");
				Roots[at] = Store.Get<scene::Character>(body)->Root;
				Viewers[at] = {{static_cast<uint32_t>(at), 1}, player, false};
			}
			Store.Observe<scene::Transform>();
			Store.Observe<ecs::Hierarchy>();
			for (int settled = 0; settled < 3; settled++)
				Publish();
		}

		Entity Make(const char *klass, Entity parent, Vector3 at) {
			const Entity made = Store.CreateInstance(ecs::Classes::Find(Name(klass)), klass);
			if (!Store.SetParent(made, parent)) Refuse("no instance");
			Store.Set(made, scene::Transform{core::CFrame{at}});
			return made;
		}

		// Every player walks, and the server chooses.
		void Publish() {
			const float forward = (Steps++ / 64) % 2 == 0 ? 1.0f : -1.0f;
			for (const Entity root : Roots)
				Store.GetMutable<scene::Transform>(root)->Frame.Position.X += forward;
			Cells.Prepare(Store, Viewers, Steps);
			Store.ClearChanges();
		}
	};

	template <int Side> Wide<Side> &WideOf() {
		static std::unique_ptr<Wide<Side>> kept;
		if (kept == nullptr) {
			kept = std::make_unique<Wide<Side>>();
			if (std::atexit([] { kept.reset(); }) != 0) Refuse("no exit handler");
		}
		return *kept;
	}

	template <int Side> void Walks() {
		for (int look = 0; look < LOOKS; look++)
			WideOf<Side>().Publish();
	}
	template <int Side> void Shoots() {
		static Entity last;
		Wide<Side> &wide = WideOf<Side>();
		for (int look = 0; look < LOOKS; look++) {
			if (wide.Store.Alive(last)) wide.Store.Destroy(last);
			const float half = static_cast<float>(Side) * CELL * 0.5f;
			last = wide.Make("Part", scene::WorkspaceOf(wide.Store), {half, 8.0f, half});
			wide.Publish();
		}
	}
	template <int Side> void Comes() {
		Wide<Side> &wide = WideOf<Side>();
		static size_t next = 0;
		for (int look = 0; look < LOOKS; look += 2) {
			const std::array out{wide.Houses[next++ % wide.Houses.size()]};
			core::ByteWriter bytes;
			if (!wide.Store.Shelve(out, bytes)) Refuse("a house did not leave");
			wide.Publish();
			std::vector<Entity> back;
			core::ByteReader reader(bytes.Bytes());
			if (!wide.Store.Unshelve(reader, back)) Refuse("a house did not come back");
			wide.Publish();
		}
	}
	template <int Side> void Slides() {
		Wide<Side> &wide = WideOf<Side>();
		for (int look = 0; look < LOOKS; look++) {
			wide.Store.template GetMutable<scene::Transform>(wide.Region)->Frame.Position.X +=
				(wide.Steps / 64) % 2 == 0 ? 0.5f : -0.5f;
			wide.Publish();
		}
	}
}

using namespace cellinterest_bench;

BENCH("Eight players walk · 63 thousand instances", LOOKS) {
	Walks<63>();
}
BENCH("Eight players walk · 250 thousand instances", LOOKS) {
	Walks<125>();
}
BENCH("Eight players walk · a million instances", LOOKS) {
	Walks<250>();
}
BENCH("And a part made and one dropped each publish · 63 thousand instances", LOOKS) {
	Shoots<63>();
}
BENCH("And a part made and one dropped each publish · 250 thousand instances", LOOKS) {
	Shoots<125>();
}
BENCH("And a part made and one dropped each publish · a million instances", LOOKS) {
	Shoots<250>();
}
BENCH("And a cell leaving the world or coming back · 63 thousand instances", LOOKS) {
	Comes<63>();
}
BENCH("And a cell leaving the world or coming back · 250 thousand instances", LOOKS) {
	Comes<125>();
}
BENCH("And a cell leaving the world or coming back · a million instances", LOOKS) {
	Comes<250>();
}
BENCH("And a group region moving each publish · 63 thousand instances", LOOKS) {
	Slides<63>();
}
BENCH("And a group region moving each publish · 250 thousand instances", LOOKS) {
	Slides<125>();
}
BENCH("And a group region moving each publish · a million instances", LOOKS) {
	Slides<250>();
}
