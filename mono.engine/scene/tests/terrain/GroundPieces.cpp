// Worlds of one process with the same ground share what it collides with, and none of them
// can tell.

#include "terrain/GroundPieces.hpp"

#include <engine/ecs/Classes.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/parallel/Jobs.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Services.hpp>
#include <engine/scene/cameras/ActiveCamera.hpp>
#include <engine/scene/content/Terrain.hpp>
#include <engine/scene/content/TerrainGeneration.hpp>
#include <engine/scene/editable/EditableMesh.hpp>
#include <engine/scene/terrain/SmoothTerrain.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

TEST_SUITE_ID("engine.scene.groundpieces");
TEST_TIER("fast");

using namespace engine;
using namespace engine::scene;

namespace {
	float Rolling(uint64_t seed, double x, double z) {
		return float(std::sin(x * 0.05 + double(seed)) * std::cos(z * 0.043));
	}

	// One chunk as a world holds it.
	struct Stood {
		uint64_t Signature = 0;
		core::Vector3 Place;
		core::SharedArray<core::Vector3> Positions;
		core::SharedArray<uint32_t> Indices;

		bool operator==(const Stood &other) const {
			return Signature == other.Signature && Place == other.Place && Positions == other.Positions &&
				   Indices == other.Indices;
		}
	};
	using Ground = std::map<std::pair<int32_t, int32_t>, Stood>;

	struct World {
		explicit World(uint64_t seed = 5) {
			RegisterTerrainGenerator(core::Name("ground_pieces_test.Rolling"), Rolling);
			const ecs::Entity workspace = InstallServices(Store);
			const ecs::Entity terrain = TerrainInstanceOf(Store);
			Terrain &recipe = *Store.GetMutable<Terrain>(terrain);
			recipe.Generator = core::Name("ground_pieces_test.Rolling");
			recipe.Seed = seed;
			recipe.VerticalExtent = 20.0f;
			recipe.ViewDistance = 80.0f;
			recipe.Enabled = true;
			Store.GetMutable<SmoothTerrain>(terrain)->Smooth = true;
			Eye = Store.CreateInstance(ecs::Classes::Find(core::Name("Camera")), "Eye");
			REQUIRE(Store.SetParent(Eye, workspace));
			Store.SetResource(ActiveCamera{Eye});
		}

		// One of the ticks of a walk with a hole dug and a hill raised on the way.
		void Tick(int32_t tick) {
			Store.GetMutable<Transform>(Eye)->Frame = core::CFrame({float(tick) * 9.0f, 20.0f, 4.0f});
			if (tick == 6)
				REQUIRE(EditTerrain(
					Store, {.Kind = TerrainEditKind::Subtract, .Centre = {40, 0, 6}, .Extent = {12, 12, 12}}
				));
			if (tick == 11)
				REQUIRE(EditTerrain(
					Store, {.Centre = {90, 15, -8}, .Extent = {14, 14, 14}, .Blend = 2.0f, .Material = 3}
				));
			(void)StreamTerrain(Store);
		}

		Ground Stands() {
			Ground out;
			Store.Each<const TerrainChunk, const EditableMesh, const Transform>([&](ecs::Entity,
																					const TerrainChunk &chunk,
																					const EditableMesh &mesh,
																					const Transform &placed) {
				out[{chunk.X, chunk.Z}] = {
					chunk.Signature, placed.Frame.Position, mesh.Positions, mesh.Indices
				};
			});
			return out;
		}

		ecs::Store Store{"ground-pieces"};
		ecs::Entity Eye;
	};

	constexpr int32_t TICKS = 24;

	// The ground after each tick of a world with nobody to share with.
	std::vector<Ground> Alone() {
		World world;
		std::vector<Ground> out;
		for (int32_t tick = 0; tick < TICKS; ++tick) {
			world.Tick(tick);
			out.push_back(world.Stands());
		}
		return out;
	}
}

TEST_CASE("worlds of one ground share its colliders and end every tick as one alone", "[scene][terrain]") {
	RegisterSceneClasses();
	const std::vector<Ground> alone = Alone();
	REQUIRE(alone.back().size() >= 9);

	const bool idle = parallel::Jobs::WorkerCount() == 0;
	if (idle) parallel::Jobs::Start(3);
	{
		// A server, its player a few ticks behind, and a world that only looks alike.
		World server, player, other(6);
		constexpr int32_t BEHIND = 3;
		for (int32_t tick = 0; tick < TICKS + BEHIND; ++tick) {
			INFO("tick " << tick);
			if (tick < TICKS) {
				server.Tick(tick);
				other.Tick(tick);
				CHECK(server.Stands() == alone[size_t(tick)]);
			}
			if (tick >= BEHIND) {
				player.Tick(tick - BEHIND);
				CHECK(player.Stands() == alone[size_t(tick - BEHIND)]);
			}
		}
		// All squares there are, then.
		for (int32_t tick = 0; tick < 32; ++tick)
			for (World *const world : {&server, &player, &other})
				(void)StreamTerrain(world->Store);

		const Ground left = server.Stands(), right = player.Stands(), apart = other.Stands();
		REQUIRE(left.size() == right.size());
		size_t shared = 0, mixed = 0;
		for (const auto &[square, stood] : left) {
			shared += stood.Positions.SharesWith(right.at(square).Positions) &&
							  stood.Indices.SharesWith(right.at(square).Indices)
						  ? 1
						  : 0;
			const auto at = apart.find(square);
			mixed += at != apart.end() && stood.Positions.SharesWith(at->second.Positions) ? 1 : 0;
		}
		CHECK(shared == left.size());
		CHECK(mixed == 0);
		// What was walked away from is let go.
		const auto *held = server.Store.Resource<detail::TerrainHeightsHeld>();
		REQUIRE(held != nullptr);
		REQUIRE(held->Pieces != nullptr);
		CHECK(held->Pieces->Count() == left.size());
	}
	if (idle) parallel::Jobs::Stop();
}

TEST_CASE("a piece of ground lives as long as somebody holds it", "[scene][terrain]") {
	const detail::GroundPiece::Key key{.Ground = 11, .Signature = 12, .Square = {3, -4}};
	auto held = detail::GroundPiece::Of(key);
	CHECK(detail::GroundPiece::Of(key) == held);
	for (detail::GroundPiece::Key other :
		 {detail::GroundPiece::Key{12, 12, {3, -4}},
		  detail::GroundPiece::Key{11, 13, {3, -4}},
		  detail::GroundPiece::Key{11, 12, {-4, 3}}})
		CHECK(detail::GroundPiece::Of(other) != held);
	const std::weak_ptr<detail::GroundPiece> gone = held;
	held.reset();
	CHECK(gone.expired());
}
