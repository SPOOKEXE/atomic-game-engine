// A server reads the shipped files its world names, and no others.

#include <engine/assets/Animation.hpp>
#include <engine/assets/AssetKind.hpp>
#include <engine/assets/ChunkStore.hpp>
#include <engine/assets/ContentHash.hpp>
#include <engine/assets/Manifest.hpp>
#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/game/CollisionContent.hpp>
#include <engine/game/PackagedContent.hpp>
#include <engine/game/PlanetContent.hpp>
#include <engine/game/RootMotion.hpp>
#include <engine/game/SoundLengths.hpp>
#include <engine/scene/CollisionShapes.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/scene/Sounds.hpp>
#include <engine/scene/characters/Animation.hpp>
#include <engine/scene/characters/RootMotion.hpp>
#include <engine/scene/planets/PlanetMap.hpp>
#include <engine/scene/planets/Planets.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

TEST_SUITE_ID("engine.game.packaged-content")
TEST_DEPENDS("engine.assets.packaged")
TEST_DEPENDS("engine.game.collisioncontent")
TEST_DEPENDS("engine.game.root-motion")
TEST_DEPENDS("engine.game.sounds")

using namespace engine;
using core::Name;

namespace {
	std::vector<std::byte> Taken(const core::ByteWriter &writer) {
		const std::span<const std::byte> bytes = writer.Bytes();
		return {bytes.begin(), bytes.end()};
	}

	std::vector<std::byte> Tetrahedron() {
		assets::MeshData mesh;
		for (const core::Vector3 at : {core::Vector3{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}})
			mesh.Vertices.push_back(assets::MeshVertex{{at.X, at.Y, at.Z}, {0, 1, 0}, {0, 0}});
		mesh.Indices = {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3};
		mesh.ComputeBounds();
		core::ByteWriter writer;
		REQUIRE(assets::Mesh::Write(writer, mesh));
		return Taken(writer);
	}

	std::vector<std::byte> Walk() {
		assets::AnimationData clip;
		clip.Duration = 2.0f;
		clip.Channels.push_back({.Joint = 0, .Keys = {{0, {}}, {2, core::CFrame(core::Vector3{0, 0, -4})}}});
		core::ByteWriter writer;
		REQUIRE(assets::Animation::Write(writer, clip));
		return Taken(writer);
	}

	// Silent 8 kHz 16-bit mono.
	std::vector<std::byte> Wav(uint32_t frames) {
		core::ByteWriter writer;
		const auto text = [&](std::string_view value) {
			writer.WriteRaw(reinterpret_cast<const std::byte *>(value.data()), value.size());
		};
		text("RIFF");
		writer.WriteUInt32(36 + frames * 2);
		text("WAVEfmt ");
		writer.WriteUInt32(16);
		writer.WriteUInt16(1);
		writer.WriteUInt16(1);
		writer.WriteUInt32(8000);
		writer.WriteUInt32(16000);
		writer.WriteUInt16(2);
		writer.WriteUInt16(16);
		text("data");
		writer.WriteUInt32(frames * 2);
		std::vector<std::byte> bytes = Taken(writer);
		bytes.resize(bytes.size() + frames * 2);
		return bytes;
	}

	std::shared_ptr<const scene::PlanetMap> Ball(uint32_t seed) {
		const scene::PlanetMapAbout about{.Side = scene::PLANET_MAP_SIDE[0], .Seed = seed};
		return scene::PlanetMap::Make(
			about, std::vector<scene::PlanetCell>(size_t(6) * about.Side * about.Side)
		);
	}

	struct Program {
		std::filesystem::path Root = core::Paths::Base() / "game-packaged-content";
		Program() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
		~Program() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
		void Write(std::string_view name, const std::vector<std::byte> &bytes) const {
			const auto path = Root / std::string(name);
			std::filesystem::create_directories(path.parent_path());
			std::ofstream(path, std::ios::binary)
				.write(
					reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())
				);
		}
	};

	ecs::Entity Solid(ecs::Store &store, Name geometry, Name drawn, scene::ShapeKind shape) {
		const ecs::Entity part = store.Create();
		scene::Collider collider;
		collider.Shape = shape;
		collider.Geometry = geometry;
		store.Set(part, collider);
		scene::Visual visual;
		visual.Mesh = drawn;
		store.Set(part, visual);
		return part;
	}
}

TEST_CASE("a world gets the shipped files it names and no others", "[game][packaged]") {
	const Program program;
	const Name pillar("demoassets/ice/pillar.amesh");
	const Name simple("demoassets/ice/pillar-solid.amesh");
	const Name rock("demoassets/ice/rock.amesh");
	const Name walk("demoassets/queen/walk.aanim");
	const Name wind("demoassets/ice/wind.wav");
	for (const Name mesh : {pillar, simple, rock})
		program.Write(mesh.Text(), Tetrahedron());
	program.Write(walk.Text(), Walk());
	program.Write(wind.Text(), Wav(12000));

	scene::RegisterSceneClasses();
	ecs::Store store("game.packaged");
	game::PackagedContentReader reader(program.Root);
	CHECK(reader.Update(store) == 0);
	CHECK(scene::CollisionShapesOf(store) == nullptr);

	// A box needs no mesh, whatever its part draws. A baked shape needs its own and
	// the drawn one, once for all parts.
	Solid(store, {}, rock, scene::ShapeKind::Box);
	Solid(store, simple, pillar, scene::ShapeKind::Mesh);
	Solid(store, simple, pillar, scene::ShapeKind::Mesh);
	Solid(store, Name("props/crate.amesh"), Name("props/crate.amesh"), scene::ShapeKind::Hull);
	store.Set(store.Create(), scene::AnimationClip{walk, {}});
	store.Set(store.Create(), scene::Sound{.SoundId = wind});
	CHECK(reader.Update(store) == 4);
	CHECK(reader.Update(store) == 0);

	const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
	REQUIRE(shapes != nullptr);
	CHECK(shapes->FindMesh(simple) != nullptr);
	CHECK(shapes->FindHull(pillar) != nullptr);
	CHECK(shapes->FindHull(rock) == nullptr);
	CHECK(shapes->FindHull(Name("props/crate.amesh")) == nullptr);
	const auto *motion = store.Resource<scene::RootMotionClips>();
	REQUIRE(motion != nullptr);
	CHECK(motion->Clips.contains(walk.Id()));
	CHECK(motion->Timelines.at(walk.Id()).Duration == 2.0f);
	CHECK(store.Resource<scene::SoundLengths>()->Seconds.at(wind.Id()) == 1.5);

	// A script names another one later. What is there stays.
	const ecs::Entity late = Solid(store, rock, rock, scene::ShapeKind::Hull);
	CHECK(reader.Update(store) == 1);
	CHECK(scene::CollisionShapesOf(store)->FindHull(rock) != nullptr);
	CHECK(scene::CollisionShapesOf(store)->FindMesh(simple) != nullptr);

	// A name without a file, or with a broken one, is tried once.
	program.Write("demoassets/ice/broken.amesh", {std::byte{1}, std::byte{2}});
	scene::Collider collider = *store.Get<scene::Collider>(late);
	collider.Geometry = Name("demoassets/ice/broken.amesh");
	store.Set(late, collider);
	CHECK(reader.Update(store) == 1);
	collider.Geometry = Name("demoassets/ice/absent.amesh");
	store.Set(late, collider);
	CHECK(reader.Update(store) == 0);
	collider.Geometry = Name("demoassets/ice/broken.amesh");
	store.Set(late, collider);
	CHECK(reader.Update(store) == 0);
}

TEST_CASE("the shipped content system runs once per world and leaves a replica alone", "[game][packaged]") {
	const Program program;
	const Name pillar("demoassets/ice/pillar.amesh");
	program.Write(pillar.Text(), Tetrahedron());

	scene::RegisterSceneClasses();
	for (const bool replica : {false, true}) {
		INFO("replica: " << replica);
		ecs::Store store("game.packaged.system");
		ecs::Scheduler scheduler;
		game::RegisterPackagedContentSystem(scheduler, program.Root);
		game::RegisterPackagedContentSystem(scheduler, program.Root);
		REQUIRE(scheduler.Validate().Status == ecs::SystemScheduleStatus::Ready);
		Solid(store, pillar, pillar, scene::ShapeKind::Hull);
		store.SetAdoptOnly(replica);
		scheduler.Tick(store, 1.0f / 60.0f);
		const scene::CollisionShapes *shapes = scene::CollisionShapesOf(store);
		CHECK((shapes != nullptr && shapes->FindHull(pillar) != nullptr) == !replica);
	}
}

TEST_CASE("a published store cannot give a server a shipped name", "[game][packaged][security]") {
	const Program program;
	auto store = assets::ChunkStore::Open(program.Root / "store", true);
	REQUIRE(store);
	assets::Manifest manifest;
	const auto publish = [&](std::string name, assets::AssetKind kind, const std::vector<std::byte> &bytes) {
		const assets::ContentHash hash = assets::Hasher::Of(bytes);
		REQUIRE(store->Write(hash, bytes));
		manifest.AddAsset(
			std::move(name),
			kind,
			{assets::ChunkEntry{.Hash = hash, .Bytes = static_cast<uint32_t>(bytes.size())}}
		);
	};
	publish("demoassets/ice/pillar.amesh", assets::AssetKind::Mesh, Tetrahedron());
	publish("demoassets/queen/walk.aanim", assets::AssetKind::Animation, Walk());
	publish("demoassets/ice/wind.wav", assets::AssetKind::Audio, Wav(8000));

	scene::CollisionShapes shapes;
	scene::RootMotionClips motion;
	scene::SoundLengths lengths;
	CHECK(game::AddCollisionShapesFrom(shapes, *store, manifest) == 0);
	CHECK(game::AddRootMotionClipsFrom(motion, *store, manifest) == 0);
	CHECK(game::AddSoundLengthsFrom(lengths, *store, manifest) == 0);
	CHECK(shapes.HullCount() == 0);
	CHECK(motion.Timelines.empty());
	CHECK(lengths.Seconds.empty());
}

TEST_CASE("a planet finds the map it names among shipped and published files", "[game][packaged][planet]") {
	const Program program;
	const Name moon("demoassets/orbit/planet/moon.planet");
	const Name rust("planets/rust.planet");
	program.Write(moon.Text(), Ball(3)->Write());
	program.Write("demoassets/orbit/planet/broken.planet", std::vector<std::byte>(64));

	scene::RegisterSceneClasses();
	ecs::Store world("game.packaged.planets");
	game::PackagedContentReader reader(program.Root);
	const ecs::Entity planet = world.Create();
	world.Set(planet, scene::TerrainPlanet{});
	CHECK(reader.Update(world) == 0);
	world.Set(planet, scene::TerrainPlanet{.Map = moon});
	CHECK(reader.Update(world) == 1);
	const auto held = scene::PlanetMapOf(world, moon);
	REQUIRE(held != nullptr);
	CHECK(held->Signature() == Ball(3)->Signature());
	world.Set(planet, scene::TerrainPlanet{.Map = Name("demoassets/orbit/planet/broken.planet")});
	CHECK(reader.Update(world) == 1);
	CHECK(scene::PlanetMapOf(world, Name("demoassets/orbit/planet/broken.planet")) == nullptr);
	CHECK(scene::PlanetMapOf(world, moon) == held);

	auto store = assets::ChunkStore::Open(program.Root / "store", true);
	REQUIRE(store);
	assets::Manifest manifest;
	const auto publish = [&](std::string name, const std::vector<std::byte> &bytes) {
		const assets::ContentHash hash = assets::Hasher::Of(bytes);
		REQUIRE(store->Write(hash, bytes));
		manifest.AddAsset(
			std::move(name),
			assets::KindOfName(name),
			{assets::ChunkEntry{.Hash = hash, .Bytes = static_cast<uint32_t>(bytes.size())}}
		);
	};
	publish(std::string(rust.Text()), Ball(5)->Write());
	publish("planets/broken.planet", std::vector<std::byte>(64));
	publish("planets/rust.amesh", Tetrahedron());
	// A shipped name is never the publisher's to fill.
	publish(std::string(moon.Text()), Ball(7)->Write());
	scene::PlanetMaps host;
	CHECK(game::AddPlanetMapsFrom(host, *store, manifest) == 1);
	scene::MergePlanetMaps(world, host);
	REQUIRE(scene::PlanetMapOf(world, rust) != nullptr);
	CHECK(scene::PlanetMapOf(world, rust)->Signature() == Ball(5)->Signature());
	CHECK(scene::PlanetMapOf(world, moon) == held);
}
