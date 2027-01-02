// A dedicated server collides with the mesh of a demo asset, with no content store.

#include <engine/assets/Mesh.hpp>
#include <engine/core/Bytes.hpp>
#include <engine/core/Paths.hpp>
#include <engine/ecs/Scheduler.hpp>
#include <engine/ecs/Store.hpp>
#include <engine/physics/Query.hpp>
#include <engine/scene/Components.hpp>
#include <engine/scene/Registration.hpp>
#include <engine/testing/Suite.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <server/Simulation.hpp>

TEST_SUITE_ID("server.packaged-content")
TEST_DEPENDS("engine.game.packaged-content")
TEST_DEPENDS("server.animation")

namespace {
	struct ShippedFolder {
		std::filesystem::path Root = engine::core::Paths::Base() / "server-packaged-content";
		std::filesystem::path Previous = engine::core::Paths::Assets();
		ShippedFolder() {
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
			std::filesystem::create_directories(Root / "demoassets/ice");
			engine::core::Paths::SetAssetsOverride(Root);
		}
		~ShippedFolder() {
			engine::core::Paths::SetAssetsOverride(Previous);
			std::error_code ignored;
			std::filesystem::remove_all(Root, ignored);
		}
	};
}

TEST_CASE("a prepared world stands on the drawn floor of a demo asset", "[server][packaged]") {
	using namespace engine;
	const ShippedFolder shipped;
	// A floor at the bottom and a fin at one edge, so the box round it is two high.
	assets::MeshData tray;
	for (const core::Vector3 at :
		 {core::Vector3{-1, -1, -1}, {1, -1, -1}, {1, -1, 1}, {-1, -1, 1}, {-1, 1, -1}})
		tray.Vertices.push_back(assets::MeshVertex{{at.X, at.Y, at.Z}, {0, 1, 0}, {0, 0}});
	tray.Indices = {0, 2, 1, 0, 3, 2, 0, 1, 4};
	tray.ComputeBounds();
	core::ByteWriter writer;
	REQUIRE(assets::Mesh::Write(writer, tray));
	std::ofstream(shipped.Root / "demoassets/ice/tray.amesh", std::ios::binary)
		.write(
			reinterpret_cast<const char *>(writer.Bytes().data()),
			static_cast<std::streamsize>(writer.Bytes().size())
		);

	server::RegisterServerComponents();
	scene::RegisterSceneClasses();
	const auto surface = [](const char *mesh) {
		ecs::Store store("server.packaged");
		ecs::Scheduler scheduler;
		server::PrepareSimulation(store, scheduler, 0.0);
		const ecs::Entity part = store.Create();
		store.Set(part, scene::Transform{});
		store.Set(part, scene::Bounds{core::Vector3{1, 1, 1}});
		scene::Visual visual;
		visual.Mesh = core::Name(mesh);
		store.Set(part, visual);
		scene::Collider collider;
		collider.Extent = core::Vector3{1, 1, 1};
		collider.Shape = scene::ShapeKind::Mesh;
		collider.Geometry = core::Name(mesh);
		store.Set(part, collider);
		for (int tick = 0; tick < 2; ++tick) {
			store.ClearChanges();
			store.AdvanceTick(1.0f / 30.0f);
			scheduler.RunPhases(store, ecs::Phase::Input, ecs::Phase::Replication);
		}
		const auto hit =
			physics::Raycast(store, core::Ray{core::Vector3{0.25f, 5, 0.25f}, core::Vector3{0, -1, 0}}, 20);
		REQUIRE(hit);
		return hit->Position.Y;
	};
	CHECK(surface("demoassets/ice/tray.amesh") == Catch::Approx(-1).margin(0.01));
	// Without a file the part is still solid, as its box.
	CHECK(surface("demoassets/ice/absent.amesh") == Catch::Approx(1).margin(0.01));
}
